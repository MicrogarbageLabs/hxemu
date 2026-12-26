/* hxe_ini.h -- the INI files MicrogarbageOS's vm.cfg uses: [section]
 * headers, key = value lines, '#' and ';' comments (at the start of a line,
 * or after whitespace), values optionally in double quotes. A native parser:
 * no third-party config library.
 *
 * Several texts can be read into one hxe_ini (a board file, then the command
 * line's additions): a section seen again gets the new keys, and a key seen
 * again takes the new value. Each section remembers the directory its text
 * came from, for the relative paths in it, and each key its file and line,
 * for messages. */
#ifndef HXE_INI_H
#define HXE_INI_H

#include <stddef.h>

typedef struct hxe_ini_key {
    char *key, *value;
    const char *file;
    int   line;
    int   used;               /* looked up: a key nobody asked for is reported */
} hxe_ini_key;

typedef struct hxe_ini_section {
    char        *name;
    char        *dir;         /* where relative paths in it start */
    const char  *file;
    int          line;
    hxe_ini_key *keys;
    int          nkeys, cap;
} hxe_ini_section;

typedef struct hxe_ini {
    hxe_ini_section *secs;
    int              nsecs, cap;
    char           **files;   /* the names, kept for the keys' messages */
    int              nfiles;
} hxe_ini;

/* 0, or -1 with "file:line: why" in err */
int  hxe_ini_parse(hxe_ini *ini, const char *text, const char *file, const char *dir, char *err, size_t errlen);
void hxe_ini_free(hxe_ini *ini);
hxe_ini_section *hxe_ini_section_get(hxe_ini *ini, const char *name);
hxe_ini_key     *hxe_ini_key_get(hxe_ini_section *s, const char *key);   /* marks it used */
const char      *hxe_ini_get(hxe_ini_section *s, const char *key);       /* NULL if absent */

#endif
