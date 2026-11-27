/*
SVG Vector
Copyright (C) 2026 hjmeneses

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

#include "font-index.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

#define MAX_DEPTH 8
#define MAX_NAME_TABLE (1u << 20)
#define MAX_FONT_FILE (256u << 20)
#define MAX_NAMES 32

/* ------------------------------------------------------------------------- */
/* Cadenas y archivos                                                        */

static char *dup_str(const char *s)
{
	size_t n = strlen(s) + 1;
	char *d = malloc(n);
	if (d)
		memcpy(d, s, n);
	return d;
}

static char *dup_lower_trim(const char *s, size_t len)
{
	while (len && isspace((unsigned char)*s)) {
		s++;
		len--;
	}
	while (len && isspace((unsigned char)s[len - 1]))
		len--;
	char *d = malloc(len + 1);
	if (!d)
		return NULL;
	for (size_t i = 0; i < len; i++)
		d[i] = (char)tolower((unsigned char)s[i]);
	d[len] = 0;
	return d;
}

static bool ends_with_ci(const char *s, const char *suffix)
{
	size_t a = strlen(s), b = strlen(suffix);
	if (a < b)
		return false;
	for (size_t i = 0; i < b; i++)
		if (tolower((unsigned char)s[a - b + i]) != tolower((unsigned char)suffix[i]))
			return false;
	return true;
}

static char *join_path(const char *dir, const char *name)
{
	size_t a = strlen(dir), b = strlen(name);
	char *p = malloc(a + b + 2);
	if (!p)
		return NULL;
	memcpy(p, dir, a);
	p[a] = '/';
	memcpy(p + a + 1, name, b + 1);
	return p;
}

#ifdef _WIN32
static wchar_t *utf8_to_wide(const char *s)
{
	int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
	if (n <= 0)
		return NULL;
	wchar_t *w = malloc(sizeof(wchar_t) * (size_t)n);
	if (w)
		MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
	return w;
}

static char *wide_to_utf8(const wchar_t *w)
{
	int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
	if (n <= 0)
		return NULL;
	char *s = malloc((size_t)n);
	if (s)
		WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL);
	return s;
}

static FILE *open_utf8(const char *path)
{
	wchar_t *w = utf8_to_wide(path);
	FILE *f = w ? _wfopen(w, L"rb") : NULL;
	free(w);
	return f;
}

static char *env_utf8(const wchar_t *name)
{
	const wchar_t *v = _wgetenv(name);
	return v && *v ? wide_to_utf8(v) : NULL;
}
#else
static FILE *open_utf8(const char *path)
{
	return fopen(path, "rb");
}
#endif

static bool read_at(FILE *f, uint32_t off, void *buf, size_t len)
{
	return fseek(f, (long)off, SEEK_SET) == 0 && fread(buf, 1, len, f) == len;
}

static uint16_t be16(const uint8_t *p)
{
	return (uint16_t)((p[0] << 8) | p[1]);
}

static uint32_t be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint32_t hash_str(const char *s)
{
	uint32_t h = 2166136261u;
	for (; *s; s++) {
		h ^= (unsigned char)*s;
		h *= 16777619u;
	}
	return h;
}

/* ------------------------------------------------------------------------- */
/* Índice (tabla hash por familia -> lista de caras)                         */

struct font_face {
	char *path;
	uint32_t ttc_index;
	uint16_t weight; // 100..900
	bool italic;
	bool variable;
	int width_penalty; // 0 = ancho normal, >0 = condensed/narrow/expanded
};

struct font_family {
	char *name; // minúsculas
	struct font_face *faces;
	size_t count, cap;
};

static struct {
	struct font_family *families;
	size_t count, cap;
	size_t *buckets; // índice en families + 1 (0 = vacío)
	size_t bucket_cap;
	char **extra_dirs;
	size_t extra_count;
	bool built;
} idx;

static bool rehash(size_t new_cap)
{
	size_t *b = calloc(new_cap, sizeof(*b));
	if (!b)
		return false;
	const size_t mask = new_cap - 1;
	for (size_t i = 0; i < idx.count; i++) {
		size_t pos = hash_str(idx.families[i].name) & mask;
		while (b[pos])
			pos = (pos + 1) & mask;
		b[pos] = i + 1;
	}
	free(idx.buckets);
	idx.buckets = b;
	idx.bucket_cap = new_cap;
	return true;
}

static struct font_family *find_family_bucket(const char *name_lc)
{
	if (!idx.bucket_cap)
		return NULL;
	const size_t mask = idx.bucket_cap - 1;
	size_t pos = hash_str(name_lc) & mask;
	while (idx.buckets[pos]) {
		struct font_family *fam = &idx.families[idx.buckets[pos] - 1];
		if (strcmp(fam->name, name_lc) == 0)
			return fam;
		pos = (pos + 1) & mask;
	}
	return NULL;
}

static struct font_family *get_or_add_family(const char *name_lc)
{
	struct font_family *fam = find_family_bucket(name_lc);
	if (fam)
		return fam;

	if (idx.count * 2 >= idx.bucket_cap) {
		size_t next = idx.bucket_cap ? idx.bucket_cap * 2 : 1024;
		if (!rehash(next))
			return NULL;
	}
	if (idx.count == idx.cap) {
		size_t cap = idx.cap ? idx.cap * 2 : 512;
		struct font_family *arr = realloc(idx.families, cap * sizeof(*arr));
		if (!arr)
			return NULL;
		idx.families = arr;
		idx.cap = cap;
	}

	char *name = dup_str(name_lc);
	if (!name)
		return NULL;

	size_t slot = idx.count++;
	fam = &idx.families[slot];
	memset(fam, 0, sizeof(*fam));
	fam->name = name;

	const size_t mask = idx.bucket_cap - 1;
	size_t pos = hash_str(name_lc) & mask;
	while (idx.buckets[pos])
		pos = (pos + 1) & mask;
	idx.buckets[pos] = slot + 1;
	return fam;
}

static void index_put(const char *family_lc, const char *path, uint32_t ttc_index, uint16_t weight, bool italic,
		      bool variable, int width_penalty)
{
	if (!*family_lc)
		return;
	struct font_family *fam = get_or_add_family(family_lc);
	if (!fam)
		return;

	// Evita duplicar la misma cara cuando nameID 1 y 16 coinciden
	for (size_t i = 0; i < fam->count; i++) {
		if (fam->faces[i].ttc_index == ttc_index && strcmp(fam->faces[i].path, path) == 0)
			return;
	}

	if (fam->count == fam->cap) {
		size_t cap = fam->cap ? fam->cap * 2 : 4;
		struct font_face *arr = realloc(fam->faces, cap * sizeof(*arr));
		if (!arr)
			return;
		fam->faces = arr;
		fam->cap = cap;
	}
	char *p = dup_str(path);
	if (!p)
		return;
	struct font_face f = {p, ttc_index, weight, italic, variable, width_penalty};
	fam->faces[fam->count++] = f;
}

static int width_penalty_from_style(const char *style_lc, uint16_t us_width_class)
{
	int pen = 0;
	if (us_width_class >= 1 && us_width_class <= 9 && us_width_class != 5)
		pen += abs((int)us_width_class - 5) * 4;
	if (style_lc) {
		if (strstr(style_lc, "condensed") || strstr(style_lc, "narrow") || strstr(style_lc, "compressed"))
			pen += 10;
		if (strstr(style_lc, "expanded") || strstr(style_lc, "extended"))
			pen += 10;
	}
	return pen;
}

// UTF-16BE (plataforma 3) a UTF-8 en minúsculas
static char *utf16be_to_lower(const uint8_t *p, size_t len)
{
	char *out = malloc(len * 2 + 1); // cada unidad de 2 bytes da como mucho 3 bytes; con pares, 4 por 4
	if (!out)
		return NULL;
	size_t o = 0;
	for (size_t i = 0; i + 1 < len; i += 2) {
		uint32_t c = be16(p + i);
		if (c >= 0xD800 && c <= 0xDBFF && i + 3 < len) {
			uint32_t lo = be16(p + i + 2);
			if (lo >= 0xDC00 && lo <= 0xDFFF) {
				c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
				i += 2;
			}
		}
		if (c < 0x80) {
			out[o++] = (char)tolower((int)c);
		} else if (c < 0x800) {
			out[o++] = (char)(0xC0 | (c >> 6));
			out[o++] = (char)(0x80 | (c & 0x3F));
		} else if (c < 0x10000) {
			out[o++] = (char)(0xE0 | (c >> 12));
			out[o++] = (char)(0x80 | ((c >> 6) & 0x3F));
			out[o++] = (char)(0x80 | (c & 0x3F));
		} else {
			out[o++] = (char)(0xF0 | (c >> 18));
			out[o++] = (char)(0x80 | ((c >> 12) & 0x3F));
			out[o++] = (char)(0x80 | ((c >> 6) & 0x3F));
			out[o++] = (char)(0x80 | (c & 0x3F));
		}
	}
	out[o] = 0;
	return out;
}

// Lee familias (nameID 1 y 16) y estilos (OS/2, head, fvar, nameID 2/17) de una cara en 'off'
static void index_face(FILE *f, const char *path, uint32_t off, uint32_t ttc_index)
{
	uint8_t hdr[12];
	if (!read_at(f, off, hdr, sizeof(hdr)))
		return;
	const uint32_t version = be32(hdr);
	if (version != 0x00010000 && version != 0x4F54544F /* OTTO */ && version != 0x74727565 /* true */)
		return;
	const uint16_t num_tables = be16(hdr + 4);
	if (!num_tables || num_tables > 512)
		return;

	uint8_t *dir = malloc((size_t)num_tables * 16);
	if (!dir || !read_at(f, off + 12, dir, (size_t)num_tables * 16)) {
		free(dir);
		return;
	}
	uint32_t name_off = 0, name_len = 0;
	uint32_t os2_off = 0, os2_len = 0;
	uint32_t head_off = 0, head_len = 0;
	bool is_variable = false;
	for (uint16_t i = 0; i < num_tables; i++) {
		const uint8_t *rec = dir + i * 16;
		if (!memcmp(rec, "name", 4)) {
			name_off = be32(rec + 8);
			name_len = be32(rec + 12);
		} else if (!memcmp(rec, "OS/2", 4)) {
			os2_off = be32(rec + 8);
			os2_len = be32(rec + 12);
		} else if (!memcmp(rec, "head", 4)) {
			head_off = be32(rec + 8);
			head_len = be32(rec + 12);
		} else if (!memcmp(rec, "fvar", 4)) {
			if (be32(rec + 12) >= 16)
				is_variable = true;
		}
	}
	free(dir);
	if (!name_off || name_len < 6 || name_len > MAX_NAME_TABLE)
		return;

	uint16_t weight = 400;
	uint16_t width_class = 5;
	bool italic = false;
	bool have_os2 = false;

	if (os2_off && os2_len >= 64) {
		uint8_t os2[64];
		if (read_at(f, os2_off, os2, sizeof(os2))) {
			uint16_t w = be16(os2 + 4);
			if (w >= 100 && w <= 999)
				weight = w;
			else if (w > 0 && w <= 9)
				weight = (uint16_t)(w * 100);
			width_class = be16(os2 + 6);
			uint16_t sel = be16(os2 + 62);
			if (sel & 0x0201u) // ITALIC (0x01) o OBLIQUE (0x200)
				italic = true;
			have_os2 = true;
		}
	}
	if (!have_os2 && head_off && head_len >= 46) {
		uint8_t head[46];
		if (read_at(f, head_off, head, sizeof(head))) {
			uint16_t mac = be16(head + 44);
			if (mac & 0x01u)
				weight = 700;
			if (mac & 0x02u)
				italic = true;
		}
	}

	uint8_t *nt = malloc(name_len);
	if (!nt || !read_at(f, name_off, nt, name_len)) {
		free(nt);
		return;
	}

	const uint16_t count = be16(nt + 2), str_base = be16(nt + 4);
	char *families[MAX_NAMES];
	size_t nfam = 0;
	char *style2 = NULL, *style17 = NULL;

	for (uint32_t i = 0; i < count && 6u + (i + 1) * 12u <= name_len; i++) {
		const uint8_t *r = nt + 6 + i * 12;
		const uint16_t platform = be16(r), encoding = be16(r + 2), language = be16(r + 4), id = be16(r + 6);
		const uint32_t len = be16(r + 8), soff = (uint32_t)str_base + be16(r + 10);
		if (id != 1 && id != 2 && id != 16 && id != 17)
			continue;
		if (soff + len > name_len || !len)
			continue;

		char *s = NULL;
		if (platform == 3 || platform == 0) {
			s = utf16be_to_lower(nt + soff, len);
		} else if (platform == 1 && encoding == 0) {
			s = dup_lower_trim((const char *)nt + soff, len);
		}
		if (!s)
			continue;

		const bool english = (platform == 3 && language == 0x409) || (platform == 1 && language == 0);
		if (id == 1 || id == 16) {
			if (nfam < MAX_NAMES)
				families[nfam++] = s;
			else
				free(s);
		} else if (id == 2 && (!style2 || english)) {
			free(style2);
			style2 = s;
		} else if (id == 17 && (!style17 || english)) {
			free(style17);
			style17 = s;
		} else {
			free(s);
		}
	}
	free(nt);

	const char *style = style17 ? style17 : style2;
	if (!italic && style && (strstr(style, "italic") || strstr(style, "oblique")))
		italic = true;
	const int wpen = width_penalty_from_style(style, width_class) + (ttc_index == 0 ? 0 : 1);

	for (size_t i = 0; i < nfam; i++) {
		index_put(families[i], path, ttc_index, weight, italic, is_variable, wpen);
		free(families[i]);
	}
	free(style2);
	free(style17);
}

static void index_file(const char *path)
{
	if (!ends_with_ci(path, ".ttf") && !ends_with_ci(path, ".otf") && !ends_with_ci(path, ".ttc"))
		return;
	FILE *f = open_utf8(path);
	if (!f)
		return;
	uint8_t hdr[12];
	if (read_at(f, 0, hdr, sizeof(hdr))) {
		if (!memcmp(hdr, "ttcf", 4)) {
			uint32_t n = be32(hdr + 8);
			if (n > 0 && n <= 256) {
				uint8_t *offs = malloc((size_t)n * 4);
				if (offs && read_at(f, 12, offs, (size_t)n * 4))
					for (uint32_t i = 0; i < n; i++)
						index_face(f, path, be32(offs + i * 4), i);
				free(offs);
			}
		} else {
			index_face(f, path, 0, 0);
		}
	}
	fclose(f);
}

struct dir_item {
	char *name;
	bool is_dir;
};

static int cmp_dir_item(const void *a, const void *b)
{
	return strcmp(((const struct dir_item *)a)->name, ((const struct dir_item *)b)->name);
}

// Recorre una carpeta en orden alfabético, para que el resultado no dependa del sistema de archivos
static void index_dir(const char *dir, int depth)
{
	if (depth > MAX_DEPTH)
		return;

	struct dir_item *items = NULL;
	size_t n = 0, cap = 0;

#ifdef _WIN32
	char *pattern = join_path(dir, "*");
	wchar_t *wpattern = pattern ? utf8_to_wide(pattern) : NULL;
	free(pattern);
	WIN32_FIND_DATAW fd;
	HANDLE h = wpattern ? FindFirstFileW(wpattern, &fd) : INVALID_HANDLE_VALUE;
	free(wpattern);
	if (h == INVALID_HANDLE_VALUE)
		return;
	do {
		if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L".."))
			continue;
		if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
			continue;
		char *name = wide_to_utf8(fd.cFileName);
		if (!name)
			continue;
		if (n == cap) {
			size_t ncap = cap ? cap * 2 : 64;
			struct dir_item *grown = realloc(items, ncap * sizeof(*grown));
			if (!grown) {
				free(name);
				break;
			}
			items = grown;
			cap = ncap;
		}
		items[n].name = name;
		items[n].is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
		n++;
	} while (FindNextFileW(h, &fd));
	FindClose(h);
#else
	DIR *d = opendir(dir);
	if (!d)
		return;
	struct dirent *ent;
	while ((ent = readdir(d))) {
		if (ent->d_name[0] == '.')
			continue;
		char *name = dup_str(ent->d_name);
		if (!name)
			continue;
		if (n == cap) {
			size_t ncap = cap ? cap * 2 : 64;
			struct dir_item *grown = realloc(items, ncap * sizeof(*grown));
			if (!grown) {
				free(name);
				break;
			}
			items = grown;
			cap = ncap;
		}
		items[n].name = name;
		items[n].is_dir = false;
		n++;
	}
	closedir(d);
#endif
	if (!items)
		return;

	qsort(items, n, sizeof(*items), cmp_dir_item);

	for (size_t i = 0; i < n; i++) {
		char *path = join_path(dir, items[i].name);
		if (!path)
			continue;
		bool directory = items[i].is_dir;
#ifndef _WIN32
		struct stat st;
		struct stat lst;
		// Sin seguir enlaces a carpetas, para no caer en ciclos
		if (lstat(path, &lst) == 0 && !S_ISLNK(lst.st_mode) && stat(path, &st) == 0)
			directory = S_ISDIR(st.st_mode);
#endif
		if (directory)
			index_dir(path, depth + 1);
		else
			index_file(path);
		free(path);
	}

	for (size_t i = 0; i < n; i++)
		free(items[i].name);
	free(items);
}

/* ------------------------------------------------------------------------- */
/* Caché en disco del índice (validado por huella de archivos/fechas/tamaño) */

#define CACHE_MAGIC "SVGVFNT1"

struct fp_item {
	char *name;
	bool is_dir;
	uint64_t mtime;
	uint64_t size;
};

static int cmp_fp_item(const void *a, const void *b)
{
	return strcmp(((const struct fp_item *)a)->name, ((const struct fp_item *)b)->name);
}

static uint64_t fnv64_bytes(uint64_t h, const void *data, size_t n)
{
	const uint8_t *p = data;
	for (size_t i = 0; i < n; i++) {
		h ^= p[i];
		h *= 1099511628211ULL;
	}
	return h;
}

static uint64_t fnv64_u64(uint64_t h, uint64_t v)
{
	return fnv64_bytes(h, &v, sizeof(v));
}

static void fingerprint_dir(const char *dir, int depth, uint64_t *h)
{
	if (depth > MAX_DEPTH)
		return;

	struct fp_item *items = NULL;
	size_t n = 0, cap = 0;

#ifdef _WIN32
	char *pattern = join_path(dir, "*");
	wchar_t *wpattern = pattern ? utf8_to_wide(pattern) : NULL;
	free(pattern);
	WIN32_FIND_DATAW fd;
	HANDLE fh = wpattern ? FindFirstFileW(wpattern, &fd) : INVALID_HANDLE_VALUE;
	free(wpattern);
	if (fh == INVALID_HANDLE_VALUE)
		return;
	do {
		if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L".."))
			continue;
		if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
			continue;
		bool is_d = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
		char *name = wide_to_utf8(fd.cFileName);
		if (!name)
			continue;
		if (!is_d && !ends_with_ci(name, ".ttf") && !ends_with_ci(name, ".otf") &&
		    !ends_with_ci(name, ".ttc")) {
			free(name);
			continue;
		}
		if (n == cap) {
			size_t ncap = cap ? cap * 2 : 64;
			struct fp_item *grown = realloc(items, ncap * sizeof(*grown));
			if (!grown) {
				free(name);
				break;
			}
			items = grown;
			cap = ncap;
		}
		items[n].name = name;
		items[n].is_dir = is_d;
		items[n].mtime = ((uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
		items[n].size = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
		n++;
	} while (FindNextFileW(fh, &fd));
	FindClose(fh);
#else
	DIR *d = opendir(dir);
	if (!d)
		return;
	struct dirent *ent;
	while ((ent = readdir(d))) {
		if (ent->d_name[0] == '.')
			continue;
		char *path = join_path(dir, ent->d_name);
		if (!path)
			continue;
		struct stat lst, st;
		bool is_d = false;
		uint64_t mt = 0, sz = 0;
		bool keep = false;
		if (lstat(path, &lst) == 0 && !S_ISLNK(lst.st_mode) && stat(path, &st) == 0) {
			if (S_ISDIR(st.st_mode)) {
				is_d = true;
				keep = true;
			} else if (S_ISREG(st.st_mode) &&
				   (ends_with_ci(ent->d_name, ".ttf") || ends_with_ci(ent->d_name, ".otf") ||
				    ends_with_ci(ent->d_name, ".ttc"))) {
				mt = (uint64_t)st.st_mtime;
				sz = (uint64_t)st.st_size;
				keep = true;
			}
		}
		free(path);
		if (!keep)
			continue;
		char *name = dup_str(ent->d_name);
		if (!name)
			continue;
		if (n == cap) {
			size_t ncap = cap ? cap * 2 : 64;
			struct fp_item *grown = realloc(items, ncap * sizeof(*grown));
			if (!grown) {
				free(name);
				break;
			}
			items = grown;
			cap = ncap;
		}
		items[n].name = name;
		items[n].is_dir = is_d;
		items[n].mtime = mt;
		items[n].size = sz;
		n++;
	}
	closedir(d);
#endif
	if (!items)
		return;

	qsort(items, n, sizeof(*items), cmp_fp_item);

	*h = fnv64_bytes(*h, dir, strlen(dir) + 1);
	*h = fnv64_u64(*h, (uint64_t)n);
	for (size_t i = 0; i < n; i++) {
		*h = fnv64_bytes(*h, items[i].name, strlen(items[i].name) + 1);
		if (items[i].is_dir) {
			char *sub = join_path(dir, items[i].name);
			if (sub) {
				fingerprint_dir(sub, depth + 1, h);
				free(sub);
			}
		} else {
			*h = fnv64_u64(*h, items[i].mtime);
			*h = fnv64_u64(*h, items[i].size);
		}
		free(items[i].name);
	}
	free(items);
}

static char *cache_file_path(bool create_dir)
{
	char *dir = NULL;
#ifdef _WIN32
	char *local = env_utf8(L"LOCALAPPDATA");
	if (local) {
		dir = join_path(local, "svg-vector");
		free(local);
	}
	if (dir && create_dir) {
		wchar_t *wd = utf8_to_wide(dir);
		if (wd) {
			CreateDirectoryW(wd, NULL);
			free(wd);
		}
	}
#elif defined(__APPLE__)
	const char *home = getenv("HOME");
	if (home && *home) {
		char *caches = join_path(home, "Library/Caches");
		if (caches) {
			if (create_dir)
				mkdir(caches, 0755);
			dir = join_path(caches, "svg-vector");
			free(caches);
		}
	}
	if (dir && create_dir)
		mkdir(dir, 0755);
#else
	const char *xdg = getenv("XDG_CACHE_HOME");
	const char *home = getenv("HOME");
	if (xdg && *xdg) {
		if (create_dir)
			mkdir(xdg, 0755);
		dir = join_path(xdg, "svg-vector");
	} else if (home && *home) {
		char *c = join_path(home, ".cache");
		if (c) {
			if (create_dir)
				mkdir(c, 0755);
			dir = join_path(c, "svg-vector");
			free(c);
		}
	}
	if (dir && create_dir)
		mkdir(dir, 0755);
#endif
	if (!dir)
		return NULL;
	char *file = join_path(dir, "fonts-v1.cache");
	free(dir);
	return file;
}

static bool cache_load(uint64_t expected_fp)
{
	char *path = cache_file_path(false);
	if (!path)
		return false;
	size_t len = 0;
	uint8_t *buf = fonts_read_file(path, &len);
	free(path);
	if (!buf || len < 20) {
		free(buf);
		return false;
	}
	if (memcmp(buf, CACHE_MAGIC, 8) != 0) {
		free(buf);
		return false;
	}
	uint64_t fp = 0;
	uint32_t total = 0;
	memcpy(&fp, buf + 8, sizeof(fp));
	memcpy(&total, buf + 16, sizeof(total));
	if (fp != expected_fp || total == 0 || total > 500000u) {
		free(buf);
		return false;
	}

	size_t pos = 20;
	for (uint32_t i = 0; i < total; i++) {
		if (pos + 12 > len)
			goto corrupt;
		uint16_t flen, plen, weight;
		uint32_t ttc;
		memcpy(&flen, buf + pos, 2);
		memcpy(&plen, buf + pos + 2, 2);
		memcpy(&ttc, buf + pos + 4, 4);
		memcpy(&weight, buf + pos + 8, 2);
		uint8_t flags = buf[pos + 10];
		int8_t wpen = (int8_t)buf[pos + 11];
		pos += 12;
		if (!flen || !plen || pos + flen + plen > len)
			goto corrupt;

		char *fam = malloc((size_t)flen + 1);
		char *fpath = malloc((size_t)plen + 1);
		if (!fam || !fpath) {
			free(fam);
			free(fpath);
			goto corrupt;
		}
		memcpy(fam, buf + pos, flen);
		fam[flen] = 0;
		memcpy(fpath, buf + pos + flen, plen);
		fpath[plen] = 0;
		pos += (size_t)flen + plen;

		index_put(fam, fpath, ttc, weight, (flags & 1u) != 0, (flags & 2u) != 0, (int)wpen);
		free(fam);
		free(fpath);
	}
	free(buf);
	return idx.count > 0;

corrupt:
	free(buf);
	// Limpia cualquier carga parcial antes de re-escanear
	for (size_t i = 0; i < idx.count; i++) {
		free(idx.families[i].name);
		for (size_t j = 0; j < idx.families[i].count; j++)
			free(idx.families[i].faces[j].path);
		free(idx.families[i].faces);
	}
	free(idx.families);
	free(idx.buckets);
	idx.families = NULL;
	idx.buckets = NULL;
	idx.count = idx.cap = idx.bucket_cap = 0;
	return false;
}

static void cache_save(uint64_t fp)
{
	char *path = cache_file_path(true);
	if (!path)
		return;
	size_t plen_str = strlen(path);
	char *tmp = malloc(plen_str + 5);
	if (!tmp) {
		free(path);
		return;
	}
	memcpy(tmp, path, plen_str);
	memcpy(tmp + plen_str, ".tmp", 5);

#ifdef _WIN32
	wchar_t *wtmp = utf8_to_wide(tmp);
	FILE *f = wtmp ? _wfopen(wtmp, L"wb") : NULL;
#else
	FILE *f = fopen(tmp, "wb");
#endif
	if (!f) {
#ifdef _WIN32
		free(wtmp);
#endif
		free(tmp);
		free(path);
		return;
	}

	uint32_t total = 0;
	for (size_t i = 0; i < idx.count; i++) {
		if (strlen(idx.families[i].name) > 65535u)
			continue;
		for (size_t j = 0; j < idx.families[i].count; j++)
			if (strlen(idx.families[i].faces[j].path) <= 65535u)
				total++;
	}

	bool ok = fwrite(CACHE_MAGIC, 1, 8, f) == 8 && fwrite(&fp, sizeof(fp), 1, f) == 1 &&
		  fwrite(&total, sizeof(total), 1, f) == 1;

	for (size_t i = 0; ok && i < idx.count; i++) {
		const size_t fl = strlen(idx.families[i].name);
		if (fl == 0 || fl > 65535u)
			continue;
		uint16_t flen = (uint16_t)fl;
		for (size_t j = 0; ok && j < idx.families[i].count; j++) {
			const struct font_face *fc = &idx.families[i].faces[j];
			const size_t pl = strlen(fc->path);
			if (pl == 0 || pl > 65535u)
				continue;
			uint16_t plen = (uint16_t)pl;
			uint8_t flags = (uint8_t)((fc->italic ? 1u : 0u) | (fc->variable ? 2u : 0u));
			int wp = fc->width_penalty;
			if (wp > 127)
				wp = 127;
			if (wp < -128)
				wp = -128;
			int8_t wpen = (int8_t)wp;
			uint8_t rec[12];
			memcpy(rec, &flen, 2);
			memcpy(rec + 2, &plen, 2);
			memcpy(rec + 4, &fc->ttc_index, 4);
			memcpy(rec + 8, &fc->weight, 2);
			rec[10] = flags;
			rec[11] = (uint8_t)wpen;
			ok = fwrite(rec, 1, 12, f) == 12 && fwrite(idx.families[i].name, 1, flen, f) == flen &&
			     fwrite(fc->path, 1, plen, f) == plen;
		}
	}
	fclose(f);

#ifdef _WIN32
	if (ok) {
		wchar_t *wpath = utf8_to_wide(path);
		if (wpath) {
			MoveFileExW(wtmp, wpath, MOVEFILE_REPLACE_EXISTING);
			free(wpath);
		}
	} else if (wtmp) {
		DeleteFileW(wtmp);
	}
	free(wtmp);
#else
	if (ok)
		rename(tmp, path);
	else
		remove(tmp);
#endif
	free(tmp);
	free(path);
}

static size_t collect_sys_dirs(char **out, size_t max_out)
{
	size_t n = 0;
#ifdef _WIN32
	char *local = env_utf8(L"LOCALAPPDATA");
	if (local && n < max_out) {
		char *p = join_path(local, "Microsoft/Windows/Fonts");
		if (p)
			out[n++] = p;
	}
	free(local);
	char *windir = env_utf8(L"WINDIR");
	if (n < max_out) {
		char *p = join_path(windir ? windir : "C:/Windows", "Fonts");
		if (p)
			out[n++] = p;
	}
	free(windir);
#elif defined(__APPLE__)
	const char *home = getenv("HOME");
	if (home && *home && n < max_out) {
		char *p = join_path(home, "Library/Fonts");
		if (p)
			out[n++] = p;
	}
	if (n < max_out)
		out[n++] = dup_str("/Library/Fonts");
	if (n < max_out)
		out[n++] = dup_str("/System/Library/Fonts");
#else
	const char *home = getenv("HOME");
	const char *xdg = getenv("XDG_DATA_HOME");
	if (xdg && *xdg && n < max_out) {
		char *p = join_path(xdg, "fonts");
		if (p)
			out[n++] = p;
	} else if (home && *home && n < max_out) {
		char *p = join_path(home, ".local/share/fonts");
		if (p)
			out[n++] = p;
	}
	if (home && *home && n < max_out) {
		char *p = join_path(home, ".fonts");
		if (p)
			out[n++] = p;
	}
	static const char *const fixed[] = {"/usr/local/share/fonts", "/usr/share/fonts", "/run/host/fonts",
					    "/run/host/user-fonts", NULL};
	for (const char *const *d = fixed; *d && n < max_out; d++) {
		char *p = dup_str(*d);
		if (p)
			out[n++] = p;
	}
#endif
	return n;
}

void fonts_add_dir(const char *dir)
{
	if (!dir || !*dir)
		return;
	char **dirs = realloc(idx.extra_dirs, (idx.extra_count + 1) * sizeof(*dirs));
	if (!dirs)
		return;
	idx.extra_dirs = dirs;
	idx.extra_dirs[idx.extra_count] = dup_str(dir);
	if (idx.extra_dirs[idx.extra_count])
		idx.extra_count++;
}

void fonts_build(void)
{
	if (idx.built)
		return;
	idx.built = true;

	char *sys_dirs[16];
	size_t nsys = collect_sys_dirs(sys_dirs, 16);

	uint64_t fp = 14695981039346656037ULL;
	if (idx.extra_count == 0) {
		for (size_t i = 0; i < nsys; i++)
			if (sys_dirs[i])
				fingerprint_dir(sys_dirs[i], 0, &fp);
		if (cache_load(fp)) {
			for (size_t i = 0; i < nsys; i++)
				free(sys_dirs[i]);
			return;
		}
	}

	// Primero las agregadas a mano, luego usuario y sistema
	for (size_t i = 0; i < idx.extra_count; i++)
		index_dir(idx.extra_dirs[i], 0);
	for (size_t i = 0; i < nsys; i++) {
		if (sys_dirs[i]) {
			index_dir(sys_dirs[i], 0);
			free(sys_dirs[i]);
		}
	}

	if (idx.extra_count == 0 && idx.count > 0)
		cache_save(fp);
}

size_t fonts_count(void)
{
	return idx.count;
}

static int face_distance(const struct font_face *f, int weight, bool italic)
{
	int cost = 0;
	if (f->italic != italic)
		cost += 2000;
	// Una fuente variable puede cubrir cualquier peso vía eje 'wght'
	if (!f->variable) {
		int diff = (int)f->weight - weight;
		int adiff = diff < 0 ? -diff : diff;
		cost += adiff * 2;
		// Desempate estilo CSS: para pesos pesados preferimos más grueso; para ligeros, más fino
		if (weight >= 600 && diff < 0)
			cost += 1;
		else if (weight <= 400 && diff > 0)
			cost += 1;
	}
	cost += f->width_penalty;
	return cost;
}

bool fonts_find_styled(const char *family, int weight, bool italic, struct font_match *out)
{
	if (!family)
		return false;
	if (weight < 100)
		weight = 400;
	if (weight > 900)
		weight = 900;

	char *lc = dup_lower_trim(family, strlen(family));
	if (!lc)
		return false;
	struct font_family *fam = find_family_bucket(lc);
	free(lc);
	if (!fam || !fam->count)
		return false;

	const struct font_face *best = &fam->faces[0];
	int best_cost = face_distance(best, weight, italic);
	for (size_t i = 1; i < fam->count; i++) {
		int c = face_distance(&fam->faces[i], weight, italic);
		if (c < best_cost) {
			best = &fam->faces[i];
			best_cost = c;
		}
	}

	out->path = best->path;
	out->ttc_index = best->ttc_index;
	out->weight = best->weight;
	out->italic = best->italic;
	out->variable = best->variable;
	return true;
}

bool fonts_find(const char *family, struct font_match *out)
{
	return fonts_find_styled(family, 400, false, out);
}

/* ------------------------------------------------------------------------- */
/* Listas de CSS, genéricos y cadena de fallback                             */

static const char *const generic_sans[] = {"arial",       "helvetica", "helvetica neue", "segoe ui", "liberation sans",
					   "dejavu sans", "noto sans", "open sans",      "freesans", "cantarell",
					   NULL};
static const char *const generic_serif[] = {"times new roman", "times",     "liberation serif", "dejavu serif",
					    "noto serif",      "freeserif", "georgia",          NULL};
static const char *const generic_mono[] = {
	"consolas",         "courier new",    "menlo",    "monaco",  "liberation mono",
	"dejavu sans mono", "noto sans mono", "freemono", "courier", NULL};
static const char *const generic_cursive[] = {"comic sans ms", "apple chancery", "z003", NULL};
static const char *const generic_fantasy[] = {"impact", "papyrus", NULL};
static const char *const generic_system[] = {
	"segoe ui", "sf pro text", ".sf ns", "helvetica neue", "cantarell", "ubuntu", "noto sans", "dejavu sans", NULL};

// Respaldo multi-escritura cuando un glifo falta en la fuente principal (símbolos, CJK, árabe...)
static const char *const fallback_scripts[] = {"segoe ui symbol",
					       "dejavu sans",
					       "noto sans",
					       "noto sans symbols",
					       "noto sans symbols 2",
					       "yu gothic",
					       "meiryo",
					       "microsoft yahei",
					       "malgun gothic",
					       "hiragino sans",
					       "pingfang sc",
					       "noto sans cjk jp",
					       "noto sans cjk sc",
					       "wenquanyi zen hei",
					       "noto sans arabic",
					       "arial unicode ms",
					       "apple symbols",
					       "freesans",
					       NULL};

static bool find_first(const char *const *list, int weight, bool italic, struct font_match *out)
{
	for (; *list; list++)
		if (fonts_find_styled(*list, weight, italic, out))
			return true;
	return false;
}

static const char *const *generic_list(const char *name_lc)
{
	if (!strcmp(name_lc, "sans-serif"))
		return generic_sans;
	if (!strcmp(name_lc, "serif"))
		return generic_serif;
	if (!strcmp(name_lc, "monospace"))
		return generic_mono;
	if (!strcmp(name_lc, "cursive"))
		return generic_cursive;
	if (!strcmp(name_lc, "fantasy"))
		return generic_fantasy;
	if (!strcmp(name_lc, "system-ui") || !strcmp(name_lc, "-apple-system") ||
	    !strcmp(name_lc, "blinkmacsystemfont"))
		return generic_system;
	return NULL;
}

static size_t append_unique(struct font_match *out, size_t count, size_t max_out, const struct font_match *m)
{
	if (count >= max_out)
		return count;
	for (size_t i = 0; i < count; i++)
		if (out[i].ttc_index == m->ttc_index && strcmp(out[i].path, m->path) == 0)
			return count;
	out[count] = *m;
	return count + 1;
}

size_t fonts_resolve_chain(const char *css_list, int weight, bool italic, struct font_match *out, size_t max_out)
{
	size_t count = 0;
	const char *p = css_list ? css_list : "";
	while (*p && count < max_out) {
		const char *end = strchr(p, ',');
		size_t len = end ? (size_t)(end - p) : strlen(p);

		// Quita espacios y comillas: 'Open Sans' -> open sans
		char *name = dup_lower_trim(p, len);
		if (name) {
			size_t n = strlen(name);
			if (n >= 2 && (name[0] == '\'' || name[0] == '"') && name[n - 1] == name[0]) {
				memmove(name, name + 1, n - 2);
				name[n - 2] = 0;
			}
			struct font_match m;
			const char *const *generic = generic_list(name);
			if (generic ? find_first(generic, weight, italic, &m)
				    : fonts_find_styled(name, weight, italic, &m))
				count = append_unique(out, count, max_out, &m);
			free(name);
		}
		if (!end)
			break;
		p = end + 1;
	}

	// Sans-serif del sistema como respaldo principal
	struct font_match m;
	if (find_first(generic_sans, weight, italic, &m))
		count = append_unique(out, count, max_out, &m);

	// Respaldos multi-escritura para glifos faltantes
	for (const char *const *fb = fallback_scripts; *fb && count < max_out; fb++) {
		if (fonts_find_styled(*fb, weight, italic, &m))
			count = append_unique(out, count, max_out, &m);
	}

	// Último recurso si no coincidió ninguno conocido
	if (count == 0 && idx.count > 0 && idx.families[0].count > 0) {
		const struct font_face *f = &idx.families[0].faces[0];
		struct font_match any = {f->path, f->ttc_index, f->weight, f->italic, f->variable};
		count = append_unique(out, count, max_out, &any);
	}
	return count;
}

bool fonts_resolve_list(const char *css_list, struct font_match *out)
{
	return fonts_resolve_chain(css_list, 400, false, out, 1) > 0;
}

/* ------------------------------------------------------------------------- */
/* Lectura de la fuente                                                      */

uint8_t *fonts_read_file(const char *path, size_t *size)
{
	*size = 0;
	FILE *f = open_utf8(path);
	if (!f)
		return NULL;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return NULL;
	}
	long len = ftell(f);
	if (len < 12 || (unsigned long)len > MAX_FONT_FILE) {
		fclose(f);
		return NULL;
	}
	uint8_t *data = malloc((size_t)len);
	if (!data || !read_at(f, 0, data, (size_t)len)) {
		free(data);
		fclose(f);
		return NULL;
	}
	fclose(f);
	*size = (size_t)len;
	return data;
}

uint8_t *fonts_read_sfnt(const struct font_match *m, size_t *size)
{
	size_t len = 0;
	uint8_t *data = fonts_read_file(m->path, &len);
	if (!data) {
		*size = 0;
		return NULL;
	}
	if (memcmp(data, "ttcf", 4) != 0) {
		*size = len;
		return data;
	}

	/*
	 * .ttc: los desplazamientos de las tablas son absolutos dentro del archivo, así que basta con
	 * copiar el directorio de la subfuente al inicio. Cabe porque todos los directorios están antes
	 * de los datos de las tablas; se verifica por si acaso.
	 */
	const uint32_t n = be32(data + 8);
	if (m->ttc_index >= n || 12u + (n * 4u) > (uint32_t)len)
		goto bad;
	const uint32_t off = be32(data + 12 + m->ttc_index * 4);
	if ((uint64_t)off + 12 > (uint64_t)len)
		goto bad;
	const uint16_t num_tables = be16(data + off + 4);
	const uint32_t dir_len = 12u + 16u * num_tables;
	if ((uint64_t)off + dir_len > (uint64_t)len)
		goto bad;
	for (uint16_t i = 0; i < num_tables; i++) {
		uint32_t table_off = be32(data + off + 12 + i * 16 + 8);
		if (table_off < dir_len)
			goto bad; // una tabla quedaría pisada
	}
	memmove(data, data + off, dir_len);
	*size = len;
	return data;

bad:
	free(data);
	*size = 0;
	return NULL;
}

void fonts_free(void)
{
	for (size_t i = 0; i < idx.count; i++) {
		free(idx.families[i].name);
		for (size_t j = 0; j < idx.families[i].count; j++)
			free(idx.families[i].faces[j].path);
		free(idx.families[i].faces);
	}
	free(idx.families);
	free(idx.buckets);
	for (size_t i = 0; i < idx.extra_count; i++)
		free(idx.extra_dirs[i]);
	free(idx.extra_dirs);
	memset(&idx, 0, sizeof(idx));
}
