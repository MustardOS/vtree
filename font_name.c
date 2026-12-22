// font_name.c — the names Settings shows for the font files (pure; see font_name.h)
#include "font_name.h"
#include "text_fit.h"
#include <string.h>

// Append src to the string in out, as much as fits, with control characters
// replaced and no partial character left at a cut
static void append(char *out, size_t cap, const char *src) {
    const size_t n = strlen(out);
    text_fit_sanitise(src, out + n, cap - n);
}

void font_name_compose(const char *family, const char *style, char *out, size_t cap) {
    if (cap == 0) return;
    out[0] = '\0';
    if (!family || !family[0]) return;
    append(out, cap, family);
    // A cut family takes no style: it could fill the gap a dropped character left
    if (strlen(family) < cap - 1 && style&& style[0] && strcmp(style, "Regular") != 0) {
        append(out, cap, " ");
        append(out, cap, style);
    }
}

void font_name_finish(char *name, const char *file, const char *tag) {
    if (!name[0]) {
        append(name, FONT_NAME_LEN, tag ? tag : file);
    } else if (tag) {
        append(name, FONT_NAME_LEN, " (");
        append(name, FONT_NAME_LEN, tag);
        append(name, FONT_NAME_LEN, ")");
    }
}
