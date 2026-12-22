#ifndef UI_AUDIO_H
#define UI_AUDIO_H

#include "appcontext.h"

/* The UI sound effects.  The audio device is private to ui_audio.c. */

/* Open the device when UI sounds are on and close it when they are off.  Call at
 * startup and once per frame, so that every way of changing the setting is seen. */
void ui_audio_sync(const AppContext *ctx);
void ui_audio_close(void);
void ui_sound_navigate(AppContext *ctx);
void ui_sound_confirm(AppContext *ctx);
void ui_sound_back(AppContext *ctx);
void ui_sound_mark(AppContext *ctx);
void ui_sound_tab(AppContext *ctx);
void ui_sound_osk_type(AppContext *ctx);
void ui_sound_osk_bksp(AppContext *ctx);

#endif /* UI_AUDIO_H */
