/* hxe_json.h -- enough JSON for the Debug Adapter Protocol: a reader into a
 * small tree, and a writer that appends to a growing buffer. */
#ifndef HXE_JSON_H
#define HXE_JSON_H

#include <stdbool.h>
#include <stddef.h>

typedef enum { HXE_J_NULL, HXE_J_BOOL, HXE_J_NUM, HXE_J_STR, HXE_J_ARR, HXE_J_OBJ } hxe_jtype;

typedef struct hxe_json {
    hxe_jtype        type;
    bool             b;
    double           num;
    char            *str;      /* strings: UTF-8 */
    char           **keys;     /* objects: a key per child */
    struct hxe_json *kids;
    int              n;
} hxe_json;

/* parse text into *out; 0 ok, -1 on bad JSON. Free with hxe_json_free. */
int  hxe_json_parse(const char *text, size_t len, hxe_json *out);
void hxe_json_free(hxe_json *j);

const hxe_json *hxe_json_get(const hxe_json *obj, const char *key);          /* NULL if absent */
const char     *hxe_json_str(const hxe_json *obj, const char *key, const char *dflt);
double          hxe_json_num(const hxe_json *obj, const char *key, double dflt);
bool            hxe_json_bool(const hxe_json *obj, const char *key, bool dflt);

/* the writer */
typedef struct hxe_jbuf { char *s; size_t n, cap; } hxe_jbuf;
void hxe_jb_add(hxe_jbuf *b, const char *s);
void hxe_jb_addf(hxe_jbuf *b, const char *fmt, ...);
void hxe_jb_str(hxe_jbuf *b, const char *s);       /* a quoted, escaped string */
void hxe_jb_free(hxe_jbuf *b);

#endif
