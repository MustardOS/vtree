#ifndef FILEOP_H
#define FILEOP_H

#include <sys/stat.h>
#include "appcontext.h"

/* Directory loading, file operations and the string and path helpers. */

// Fill pane p_idx from path.  On false the pane keeps its previous path and list.
bool  load_dir(AppContext *ctx, int p_idx, const char *path);
// The copies report into prog and stop early once prog->abort_requested is set
int   copy_path(const char *src, const char *dest, PasteProgress *prog);
int   copy_path_durable(const char *src, const char *dest, PasteProgress *prog);  // as copy_path, but fsyncs files and directories (cross-device moves)
int   delete_path(const char *path);
// Regular files under path; sets *seen if the folder avoid is at or below path
int   count_files(const char *path, const struct stat *avoid, bool *seen);
// False only for filesystems known to lack symlinks (FAT, exFAT, FUSE block)
bool  fs_supports_symlinks(const char *path);
char *trim(char *str);
void  format_size(long long bytes, char *out);
void  join_path(char *out, const char *dir, const char *name);
void  copy_str(char *dst, const char *src, size_t dst_size);  // safe, always-terminating strncpy replacement

#endif /* FILEOP_H */
