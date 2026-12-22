# vTree Makefile
# Builds for the host by default; cross-compile by setting CC and SYSROOT.
#
# Usage:
#   make                  — debug build (sanitizers, symbols)
#   make release          — optimised release build
#   make clean            — remove build artefacts
#
# Cross-compile for MustardOS (AArch64): source the environment script, then
#   source ~/dev/x-tools/h700-muos-cc.sh && make CC="$CC" release

CC      ?= gcc
TARGET  := vtree

SRCS    := main.c config.c fileop.c viewer.c hexview.c imgview.c keyboard.c snake.c lang.c ui_audio.c render.c fonts.c icons.c settings.c diskinfo.c paste.c explorer.c dialogs.c menu.c fileactions.c ui_draw.c ui_shapes.c ui_colour.c osk_layout.c osk_field.c settings_layout.c text_fit.c ui_scale.c flat_palette.c explorer_layout.c flat_layout.c hint_markup.c hint_line.c hint_keys.c kbd_labels.c json_format.c text_lines.c perf.c redraw.c text_cache.c img_probe.c img_scale.c font_name.c font_list.c
OBJS    := $(SRCS:.c=.o)

SDL2_CFLAGS :=
SDL2_LIBS   := -lSDL2

CFLAGS_COMMON := -Wall -Wextra -std=c99 $(SDL2_CFLAGS) \
                 -DSDL_MAIN_HANDLED \
                 -D_POSIX_C_SOURCE=200809L \
                 -D_LARGEFILE_SOURCE -D_FILE_OFFSET_BITS=64
# _FILE_OFFSET_BITS=64 makes off_t/stat/fseeko/ftello 64-bit on 32-bit targets:
# required for >2 GB files and so copy_file_range's loff_t* offsets match off_t.
# A no-op on 64-bit (the AArch64 target). _LARGEFILE_SOURCE exposes fseeko/ftello.

LIBS := $(SDL2_LIBS) -lSDL2_ttf -lSDL2_image -lm -lpthread

# Each compile also writes a .d file listing the project headers it read, so a
# header change rebuilds exactly the objects that include it.
DEPFLAGS := -MMD -MP

# Debug (default)
CFLAGS  := $(CFLAGS_COMMON) -g -O0 -fsanitize=address,undefined $(DEPFLAGS)
LDFLAGS := -fsanitize=address,undefined

# Release — with runtime hardening (FORTIFY needs -O1+; stack canaries).
CFLAGS_REL  := $(CFLAGS_COMMON) -O2 -DNDEBUG \
               -D_FORTIFY_SOURCE=2 -fstack-protector-strong $(DEPFLAGS)
LDFLAGS_REL :=

LIBS    := $(SDL2_LIBS) -lSDL2_ttf -lSDL2_image -lm -lpthread

.PHONY: all release clean test

all: $(TARGET)

release: CFLAGS  = $(CFLAGS_REL)
release: LDFLAGS = $(LDFLAGS_REL)
release: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $^ $(LIBS)

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

# Host unit tests of the keyboard's geometry, shapes and field logic (no display,
# no fonts opened).  Always built with the host compiler and the sanitizers,
# whatever CC is, so a cross CC does not matter.  They need the SDL2 headers; the
# field test also links SDL2 and SDL2_ttf, because osk_field.c uses utf8_next()
# and the test uses expand_tabs(), both from render.c.
HOSTCC     ?= gcc
TESTDIR    := build-test
TEST_FLAGS := -Wall -Wextra -std=c99 -g -O0 -DSDL_MAIN_HANDLED -D_POSIX_C_SOURCE=200809L \
              -fsanitize=address,undefined -fno-sanitize-recover=undefined

test: $(TESTDIR)/ui_shapes_test $(TESTDIR)/osk_layout_test $(TESTDIR)/osk_field_test $(TESTDIR)/settings_layout_test $(TESTDIR)/lang_test $(TESTDIR)/text_fit_test $(TESTDIR)/settings_tabs_test $(TESTDIR)/ui_scale_test $(TESTDIR)/config_test $(TESTDIR)/flat_palette_test $(TESTDIR)/explorer_layout_test $(TESTDIR)/flat_layout_test $(TESTDIR)/hint_markup_test $(TESTDIR)/hint_line_test $(TESTDIR)/kbd_labels_test $(TESTDIR)/hint_keys_test $(TESTDIR)/json_format_test $(TESTDIR)/text_lines_test $(TESTDIR)/perf_test $(TESTDIR)/redraw_test $(TESTDIR)/text_cache_test $(TESTDIR)/img_probe_test $(TESTDIR)/img_scale_test $(TESTDIR)/font_name_test $(TESTDIR)/font_list_test
	$(TESTDIR)/font_name_test
	$(TESTDIR)/font_list_test
	$(TESTDIR)/img_probe_test
	$(TESTDIR)/img_scale_test
	$(TESTDIR)/text_cache_test
	$(TESTDIR)/redraw_test
	$(TESTDIR)/perf_test
	$(TESTDIR)/ui_scale_test
	$(TESTDIR)/config_test
	$(TESTDIR)/lang_test lang
	$(TESTDIR)/lang_test lang --no-english
	$(TESTDIR)/lang_test lang --big
	$(TESTDIR)/text_fit_test
	$(TESTDIR)/settings_tabs_test lang
	$(TESTDIR)/ui_shapes_test
	$(TESTDIR)/osk_field_test
	$(TESTDIR)/osk_layout_test theme lang
	$(TESTDIR)/settings_layout_test theme lang
	$(TESTDIR)/flat_palette_test theme
	$(TESTDIR)/explorer_layout_test
	$(TESTDIR)/flat_layout_test
	$(TESTDIR)/hint_markup_test lang .
	$(TESTDIR)/hint_line_test
	$(TESTDIR)/kbd_labels_test
	$(TESTDIR)/hint_keys_test
	$(TESTDIR)/json_format_test
	$(TESTDIR)/text_lines_test

$(TESTDIR)/font_name_test: tests/font_name_test.c font_name.c font_name.h text_fit.c text_fit.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) -o $@ tests/font_name_test.c font_name.c text_fit.c

# font_list_test builds its font folders, links included, in a temporary directory
$(TESTDIR)/font_list_test: tests/font_list_test.c font_list.c font_list.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) -o $@ tests/font_list_test.c font_list.c

$(TESTDIR)/img_probe_test: tests/img_probe_test.c img_probe.c img_probe.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) -o $@ tests/img_probe_test.c img_probe.c

$(TESTDIR)/img_scale_test: tests/img_scale_test.c img_scale.c img_scale.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) -o $@ tests/img_scale_test.c img_scale.c -lm

$(TESTDIR)/redraw_test: tests/redraw_test.c redraw.c redraw.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) $(SDL2_CFLAGS) -o $@ tests/redraw_test.c redraw.c

# perf_test stubs vtree_log and render_cache_stats
$(TESTDIR)/perf_test: tests/perf_test.c perf.c perf.h render.h appcontext.h vtree_types.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) $(SDL2_CFLAGS) -o $@ tests/perf_test.c perf.c

$(TESTDIR)/flat_layout_test: tests/flat_layout_test.c flat_layout.c flat_layout.h ui_scale.c ui_scale.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) -o $@ tests/flat_layout_test.c flat_layout.c ui_scale.c

$(TESTDIR)/hint_markup_test: tests/hint_markup_test.c hint_markup.c hint_markup.h hint_line.c hint_line.h hint_screens.h lang.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) $(SDL2_CFLAGS) -o $@ tests/hint_markup_test.c hint_markup.c hint_line.c

$(TESTDIR)/hint_line_test: tests/hint_line_test.c hint_line.c hint_line.h hint_markup.c hint_markup.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) -o $@ tests/hint_line_test.c hint_line.c hint_markup.c

$(TESTDIR)/flat_palette_test: tests/flat_palette_test.c flat_palette.c flat_palette.h settings_layout.c settings_layout.h ui_colour.c ui_colour.h vtree_types.h tests/theme_reader.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) -o $@ tests/flat_palette_test.c flat_palette.c settings_layout.c ui_colour.c ui_scale.c -lm

$(TESTDIR)/explorer_layout_test: tests/explorer_layout_test.c explorer_layout.c explorer_layout.h flat_palette.c flat_palette.h ui_colour.c ui_scale.c ui_scale.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) -o $@ tests/explorer_layout_test.c explorer_layout.c flat_palette.c ui_colour.c ui_scale.c -lm

$(TESTDIR)/ui_shapes_test: tests/ui_shapes_test.c ui_shapes.c ui_shapes.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) -o $@ tests/ui_shapes_test.c ui_shapes.c

$(TESTDIR)/osk_layout_test: tests/osk_layout_test.c osk_layout.c osk_layout.h ui_colour.c ui_colour.h vtree_types.h tests/theme_reader.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) -o $@ tests/osk_layout_test.c osk_layout.c ui_colour.c -lm

$(TESTDIR)/settings_layout_test: tests/settings_layout_test.c settings_layout.c settings_layout.h settings_tabs.h flat_palette.c flat_palette.h ui_colour.c ui_colour.h ui_scale.c ui_scale.h vtree_types.h tests/theme_reader.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) -o $@ tests/settings_layout_test.c settings_layout.c flat_palette.c ui_colour.c ui_scale.c -lm

$(TESTDIR)/hint_keys_test: tests/hint_keys_test.c hint_keys.c hint_keys.h kbd_labels.c kbd_labels.h text_fit.c config.c config.h ui_scale.c appcontext.h vtree_types.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) $(SDL2_CFLAGS) -o $@ tests/hint_keys_test.c hint_keys.c kbd_labels.c text_fit.c config.c ui_scale.c -lSDL2

$(TESTDIR)/kbd_labels_test: tests/kbd_labels_test.c kbd_labels.c kbd_labels.h appcontext.h vtree_types.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) $(SDL2_CFLAGS) -o $@ tests/kbd_labels_test.c kbd_labels.c -lSDL2

# config_test drives config.c with files in $(TESTDIR)/cfg-test (stubs for vtree_log and copy_str)
$(TESTDIR)/config_test: tests/config_test.c config.c config.h ui_scale.c ui_scale.h appcontext.h vtree_types.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) $(SDL2_CFLAGS) -o $@ tests/config_test.c config.c ui_scale.c -lSDL2

$(TESTDIR)/ui_scale_test: tests/ui_scale_test.c ui_scale.c ui_scale.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) -o $@ tests/ui_scale_test.c ui_scale.c

$(TESTDIR)/text_fit_test: tests/text_fit_test.c text_fit.c text_fit.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) -o $@ tests/text_fit_test.c text_fit.c

$(TESTDIR)/settings_tabs_test: tests/settings_tabs_test.c settings_tabs.h settings_layout.c settings_layout.h flat_palette.c flat_palette.h ui_colour.c ui_colour.h vtree_types.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) -o $@ tests/settings_tabs_test.c settings_layout.c flat_palette.c ui_colour.c ui_scale.c -lm

# lang_test drives lang.c with its own files in $(TESTDIR)/lang (stubs for vtree_log and copy_str)
$(TESTDIR)/lang_test: tests/lang_test.c lang.c lang.h fileop.h appcontext.h hint_markup.c hint_markup.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) $(SDL2_CFLAGS) -o $@ tests/lang_test.c lang.c hint_markup.c

# osk_field.c takes utf8_next() from render.c, which links the SDL libraries.
$(TESTDIR)/osk_field_test: tests/osk_field_test.c osk_field.c osk_field.h render.c render.h text_cache.c text_cache.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) $(SDL2_CFLAGS) -o $@ tests/osk_field_test.c osk_field.c render.c text_cache.c -lSDL2_ttf -lSDL2

$(TESTDIR)/text_cache_test: tests/text_cache_test.c text_cache.c text_cache.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) -DTEXT_CACHE_TEST_ALLOC -o $@ tests/text_cache_test.c text_cache.c

$(TESTDIR)/json_format_test: tests/json_format_test.c json_format.c json_format.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) -o $@ tests/json_format_test.c json_format.c

$(TESTDIR)/text_lines_test: tests/text_lines_test.c text_lines.c text_lines.h
	@mkdir -p $(TESTDIR)
	$(HOSTCC) $(TEST_FLAGS) -DTEXT_LINES_TEST_ALLOC -o $@ tests/text_lines_test.c text_lines.c

# After the rules above, so that "all" stays the default goal.
-include $(OBJS:.o=.d)

clean:
	rm -f $(OBJS) $(OBJS:.o=.d) $(TARGET)
	rm -rf $(TESTDIR)