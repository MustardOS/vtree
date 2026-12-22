#ifndef FONT_NAME_H
#define FONT_NAME_H

#include <stddef.h>

/* The names Settings shows for the font files, made from the names inside the
 * fonts.  Pure: no SDL, no allocation, no global state. */

#define FONT_NAME_LEN  256   /* bytes of a name, with the NUL */

/* "Family Style", or "Family" alone when the style is missing, empty or
 * "Regular".  out is empty when there is no family name.  Both come from the font
 * file, so control characters become '?'; a long name is cut at a character
 * start.  family and style may be NULL; cap 0 does nothing. */
void font_name_compose(const char *family, const char *style, char *out, size_t cap);

/* Turn name (FONT_NAME_LEN bytes, composed from the font) into what is shown.
 * tag is NULL, or what tells this file from others of the same file name.  An
 * empty name becomes the tag, or else file; otherwise a tag gives "name (tag)". */
void font_name_finish(char *name, const char *file, const char *tag);

#endif /* FONT_NAME_H */
