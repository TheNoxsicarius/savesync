/* Where Eden keeps profiles and saves, and how to replace a save folder safely. */
#ifndef EDEN_H
#define EDEN_H

#include <stddef.h>
#include <stdint.h>

#define EDEN_PATH 1024
#define EDEN_MAX_USERS 8
#define EDEN_SIZE_FILE ".yuzu_save_size" /* Eden's own bookkeeping: not part of the game's save */

typedef struct { char data[EDEN_PATH], nand[EDEN_PATH], save[EDEN_PATH]; } eden_dirs;
typedef struct { char nick[33]; char uid_hex[33]; char uuid_raw[33]; } eden_user;
typedef struct { uint64_t tid; int user; char dir[EDEN_PATH]; } eden_save;

/* data_override: Eden's data folder from our config, or "" to search the usual places */
int eden_find_dirs(const char *data_override, eden_dirs *d);
/* profiles from profiles.dat; returns the count, or -1 if it can't be read */
int eden_list_users(const eden_dirs *d, eden_user *out, int max);
/* every account save of these users (malloc'd). Repairs interrupted swaps first. -1 on failure */
int eden_list_saves(const eden_dirs *d, const eden_user *users, const int *use, int nu,
                    eden_save **out, size_t *n);
/* is an Eden process alive? extra may name one more process (may be "") */
int eden_running(const char *extra);
/* make `live` a copy of `work` (keeping Eden's size file) by renaming whole folders, so a
 * crash leaves either the old save or the new one, never a mix */
int eden_replace_save(const char *work, const char *live);

#endif
