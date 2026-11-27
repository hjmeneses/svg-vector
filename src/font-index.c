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

/* ------------------------------------------------------------------------- */
/* Índice                                                                    */

struct font_entry {
	char *family; // minúsculas
	char *path;
	uint32_t ttc_index;
	int score;
};

static struct {
	struct font_entry *items;
	size_t count, cap;
	char **extra_dirs;
	size_t extra_count;
	bool built;
} idx;

static void index_put(const char *family_lc, const char *path, uint32_t ttc_index, int score)
{
	if (!*family_lc)
		return;
	for (size_t i = 0; i < idx.count; i++) {
		struct font_entry *e = &idx.items[i];
		if (strcmp(e->family, family_lc) != 0)
			continue;
		if (score > e->score) {
			char *p = dup_str(path);
			if (!p)
				return;
			free(e->path);
			e->path = p;
			e->ttc_index = ttc_index;
			e->score = score;
		}
		return;
	}
	if (idx.count == idx.cap) {
		size_t cap = idx.cap ? idx.cap * 2 : 256;
		struct font_entry *items = realloc(idx.items, cap * sizeof(*items));
		if (!items)
			return;
		idx.items = items;
		idx.cap = cap;
	}
	struct font_entry e = {dup_str(family_lc), dup_str(path), ttc_index, score};
	if (!e.family || !e.path) {
		free(e.family);
		free(e.path);
		return;
	}
	idx.items[idx.count++] = e;
}

// Qué tan "normal" es un estilo: preferimos Regular a Bold o Italic
static int style_score(const char *style_lc)
{
	if (!style_lc || !*style_lc)
		return 1;
	int score = 0;
	if (!strcmp(style_lc, "regular") || !strcmp(style_lc, "normal") || !strcmp(style_lc, "book") ||
	    !strcmp(style_lc, "roman") || !strcmp(style_lc, "plain") || !strcmp(style_lc, "standard"))
		score += 4;
	if (strstr(style_lc, "italic") || strstr(style_lc, "oblique"))
		score -= 3;
	if (strstr(style_lc, "bold") || strstr(style_lc, "black") || strstr(style_lc, "heavy"))
		score -= 2;
	if (strstr(style_lc, "light") || strstr(style_lc, "thin") || strstr(style_lc, "condensed"))
		score -= 1;
	return score;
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

#define MAX_NAMES 32

// Salta un INDEX de CFF; devuelve la posición siguiente o 0 si no cabe
static size_t cff_skip_index(const uint8_t *b, size_t n, size_t pos, size_t *first_start, size_t *first_end)
{
	if (pos + 2 > n)
		return 0;
	const uint16_t count = be16(b + pos);
	if (!count)
		return pos + 2;
	if (pos + 3 > n)
		return 0;
	const uint8_t off_size = b[pos + 2];
	if (off_size < 1 || off_size > 4)
		return 0;
	const size_t offs = pos + 3;
	if (offs + (size_t)(count + 1) * off_size > n)
		return 0;
	uint32_t o[2] = {0, 0}, last = 0;
	for (int k = 0; k < 2; k++)
		for (uint8_t j = 0; j < off_size; j++)
			o[k] = (o[k] << 8) | b[offs + (size_t)k * off_size + j];
	for (uint8_t j = 0; j < off_size; j++)
		last = (last << 8) | b[offs + (size_t)count * off_size + j];
	const size_t data = offs + (size_t)(count + 1) * off_size - 1; // los desplazamientos empiezan en 1
	if (first_start) {
		*first_start = data + o[0];
		*first_end = data + o[1];
	}
	return data + last;
}

/*
 * ¿El CFF es CID-keyed (operador ROS en el Top DICT)? El lector OTF de ThorVG 1.1 no los soporta y
 * se sale de la memoria con ellos (fuentes CJK, Source Han...), así que no se indexan.
 * Devuelve 1 si es CID, 0 si no, -1 si no se pudo leer.
 */
static int cff_is_cid(const uint8_t *b, size_t n)
{
	if (n < 4 || b[0] != 1)
		return -1;
	size_t pos = cff_skip_index(b, n, b[2], NULL, NULL); // Name INDEX
	size_t start = 0, end = 0;
	if (!pos || !cff_skip_index(b, n, pos, &start, &end) || end > n || start >= end) // Top DICT INDEX
		return -1;
	for (size_t i = start; i < end;) {
		const uint8_t v = b[i];
		if (v == 12) {
			if (i + 1 < end && b[i + 1] == 30)
				return 1;
			i += 2;
		} else if (v <= 21) {
			i += 1;
		} else if (v == 28) {
			i += 3;
		} else if (v == 29) {
			i += 5;
		} else if (v == 30) { // real: nibbles hasta 0xf
			i++;
			while (i < end && (b[i] & 0x0F) != 0x0F && (b[i] & 0xF0) != 0xF0)
				i++;
			i++;
		} else if (v >= 32 && v <= 246) {
			i += 1;
		} else if (v >= 247 && v <= 254) {
			i += 2;
		} else {
			return -1;
		}
	}
	return 0;
}

// Lee familias (nameID 1 y 16) y estilos (2 y 17) de una fuente cuyo directorio está en 'off'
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
	uint32_t name_off = 0, name_len = 0, cff_off = 0, cff_len = 0;
	for (uint16_t i = 0; i < num_tables; i++) {
		if (!memcmp(dir + i * 16, "name", 4)) {
			name_off = be32(dir + i * 16 + 8);
			name_len = be32(dir + i * 16 + 12);
		} else if (!memcmp(dir + i * 16, "CFF ", 4)) {
			cff_off = be32(dir + i * 16 + 8);
			cff_len = be32(dir + i * 16 + 12);
		}
	}
	free(dir);
	if (!name_off || name_len < 6 || name_len > MAX_NAME_TABLE)
		return;

	// OpenType con contornos CFF: solo si ThorVG lo puede leer (sin CFF2 y sin CID)
	if (version == 0x4F54544F) {
		if (!cff_off || cff_len < 4)
			return;
		uint8_t cff[16384];
		const size_t want = cff_len < sizeof(cff) ? cff_len : sizeof(cff);
		if (!read_at(f, cff_off, cff, want) || cff_is_cid(cff, want) != 0)
			return;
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

	// El estilo tipográfico (17) es más fiel cuando existe; el 2 suele decir solo "Regular"/"Bold"
	const int score = style_score(style17 ? style17 : style2) + (ttc_index == 0 ? 0 : -1);
	for (size_t i = 0; i < nfam; i++) {
		index_put(families[i], path, ttc_index, score);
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

static int cmp_str(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

// Recorre una carpeta en orden alfabético, para que el resultado no dependa del sistema de archivos
static void index_dir(const char *dir, int depth)
{
	if (depth > MAX_DEPTH)
		return;

	char **names = NULL;
	bool *is_dir = NULL;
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
			cap = cap ? cap * 2 : 64;
			names = realloc(names, cap * sizeof(*names));
			is_dir = realloc(is_dir, cap * sizeof(*is_dir));
		}
		names[n] = name;
		is_dir[n] = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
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
		if (n == cap) {
			cap = cap ? cap * 2 : 64;
			names = realloc(names, cap * sizeof(*names));
			is_dir = realloc(is_dir, cap * sizeof(*is_dir));
		}
		names[n++] = dup_str(ent->d_name);
	}
	closedir(d);
#endif
	if (!names)
		return;

	// Orden alfabético (en Windows el arreglo is_dir va en paralelo: se reordena junto)
	char **sorted = malloc(n * sizeof(*sorted));
	if (sorted) {
		memcpy(sorted, names, n * sizeof(*sorted));
		qsort(sorted, n, sizeof(*sorted), cmp_str);
	}

	for (size_t i = 0; sorted && i < n; i++) {
		char *path = join_path(dir, sorted[i]);
		if (!path)
			continue;
		bool directory = false;
#ifdef _WIN32
		for (size_t j = 0; j < n; j++)
			if (names[j] == sorted[i])
				directory = is_dir[j];
#else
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
		free(names[i]);
	free(names);
	free(is_dir);
	free(sorted);
}

static void index_dir_joined(const char *base, const char *sub)
{
	if (!base)
		return;
	char *p = join_path(base, sub);
	if (p) {
		index_dir(p, 0);
		free(p);
	}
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

	// Primero las agregadas a mano, luego usuario y sistema
	for (size_t i = 0; i < idx.extra_count; i++)
		index_dir(idx.extra_dirs[i], 0);

#ifdef _WIN32
	char *local = env_utf8(L"LOCALAPPDATA");
	index_dir_joined(local, "Microsoft/Windows/Fonts");
	free(local);
	char *windir = env_utf8(L"WINDIR");
	index_dir_joined(windir ? windir : "C:/Windows", "Fonts");
	free(windir);
#elif defined(__APPLE__)
	index_dir_joined(getenv("HOME"), "Library/Fonts");
	index_dir("/Library/Fonts", 0);
	index_dir("/System/Library/Fonts", 0);
#else
	const char *home = getenv("HOME");
	const char *xdg = getenv("XDG_DATA_HOME");
	if (xdg && *xdg)
		index_dir_joined(xdg, "fonts");
	else
		index_dir_joined(home, ".local/share/fonts");
	index_dir_joined(home, ".fonts");
	index_dir("/usr/local/share/fonts", 0);
	index_dir("/usr/share/fonts", 0);
	// OBS en Flatpak ve las fuentes del sistema anfitrión aquí
	index_dir("/run/host/fonts", 0);
	index_dir("/run/host/user-fonts", 0);
#endif
}

size_t fonts_count(void)
{
	return idx.count;
}

bool fonts_find(const char *family, struct font_match *out)
{
	if (!family)
		return false;
	char *lc = dup_lower_trim(family, strlen(family));
	if (!lc)
		return false;
	bool found = false;
	for (size_t i = 0; i < idx.count; i++) {
		if (!strcmp(idx.items[i].family, lc)) {
			out->path = idx.items[i].path;
			out->ttc_index = idx.items[i].ttc_index;
			found = true;
			break;
		}
	}
	free(lc);
	return found;
}

/* ------------------------------------------------------------------------- */
/* Listas de CSS y genéricos                                                 */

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

static bool find_first(const char *const *list, struct font_match *out)
{
	for (; *list; list++)
		if (fonts_find(*list, out))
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

bool fonts_resolve_list(const char *css_list, struct font_match *out)
{
	const char *p = css_list ? css_list : "";
	while (*p) {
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
			const char *const *generic = generic_list(name);
			bool ok = generic ? find_first(generic, out) : fonts_find(name, out);
			free(name);
			if (ok)
				return true;
		}
		if (!end)
			break;
		p = end + 1;
	}
	// Nada de la lista existe: la sans-serif del sistema, o lo que haya
	if (find_first(generic_sans, out))
		return true;
	if (idx.count) {
		out->path = idx.items[0].path;
		out->ttc_index = idx.items[0].ttc_index;
		return true;
	}
	return false;
}

/* ------------------------------------------------------------------------- */
/* Lectura de la fuente                                                      */

uint8_t *fonts_read_sfnt(const struct font_match *m, size_t *size)
{
	*size = 0;
	FILE *f = open_utf8(m->path);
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

	if (memcmp(data, "ttcf", 4) != 0) {
		*size = (size_t)len;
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
	*size = (size_t)len;
	return data;

bad:
	free(data);
	return NULL;
}

void fonts_free(void)
{
	for (size_t i = 0; i < idx.count; i++) {
		free(idx.items[i].family);
		free(idx.items[i].path);
	}
	free(idx.items);
	for (size_t i = 0; i < idx.extra_count; i++)
		free(idx.extra_dirs[i]);
	free(idx.extra_dirs);
	memset(&idx, 0, sizeof(idx));
}
