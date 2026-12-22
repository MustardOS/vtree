#ifndef SETTINGS_TABS_H
#define SETTINGS_TABS_H

/* Internal to settings.c and its tests: the shape of the settings tabs (row
 * counts, group headings and the order of the rows by their label keys).  One
 * source, so a test that checks the order and the groups checks what the page
 * uses: settings_init() compares each row table against the label lists below
 * and refuses to start if they differ.  Everything here is static const. */

#define SETTINGS_TAB_COUNT 3

/* Rows per tab, Save and Close included (they are always the last two). */
#define GENERAL_ROWS 12
#define DISPLAY_ROWS 13      /* the system fonts row is left out when there is no system font folder */
#define KEYS_ROWS    15

/* The row where each group after the first starts (the first starts at row 0).
 * Macros so that the checks below are compile-time. */
#define GENERAL_G1 5
#define GENERAL_G2 8
#define DISPLAY_G1 3
#define DISPLAY_G2 7
#define KEYS_G1    7

typedef struct { int first_row; const char *key; } SettingsGroup;

static const SettingsGroup general_groups[] = {
    { 0, "Settings_GroupBrowsing" }, { GENERAL_G1, "Settings_GroupStartup" }, { GENERAL_G2, "Settings_GroupBehaviour" } };
static const SettingsGroup display_groups[] = {
    { 0, "Settings_GroupScreen" }, { DISPLAY_G1, "Settings_GroupAppearance" }, { DISPLAY_G2, "Settings_GroupFontSizes" } };
static const SettingsGroup keys_groups[] = {
    { 0, "Settings_GroupExplorer" }, { KEYS_G1, "Settings_GroupOsk" } };

/* First row 0, strictly increasing, all before Save and Close */
typedef char general_groups_ok[(0 < GENERAL_G1 && GENERAL_G1 < GENERAL_G2 && GENERAL_G2 < GENERAL_ROWS - 2) ? 1 : -1];
typedef char display_groups_ok[(0 < DISPLAY_G1 && DISPLAY_G1 < DISPLAY_G2 && DISPLAY_G2 < DISPLAY_ROWS - 2) ? 1 : -1];
typedef char keys_groups_ok[(0 < KEYS_G1 && KEYS_G1 < KEYS_ROWS - 2) ? 1 : -1];

static const char *const settings_tab_labels[SETTINGS_TAB_COUNT] = {
    "Settings_TabGeneral", "Settings_TabDisplay", "Settings_TabKeys" };

/* The rows of each tab, in order, by label key */
static const char *const general_labels[GENERAL_ROWS] = {
    "Settings_Language", "Settings_ShowHidden", "Settings_SinglePane", "Settings_PasteToOpposite",
    "Settings_TwoMenuMode", "Settings_RememberDirs", "Settings_StartLeft", "Settings_StartRight",
    "Settings_ExecScripts", "Settings_UISounds", "Settings_SaveConfig", "Settings_Close" };
static const char *const display_labels[DISPLAY_ROWS] = {
    "Settings_Rotation", "Settings_ScreenWidth", "Settings_ScreenHeight", "Settings_ThemePreset",
    "Settings_TintIcons", "Settings_FontFile", "Settings_ShowSystemFonts", "Settings_FontList", "Settings_FontHeader",
    "Settings_FontFooter", "Settings_FontMenu", "Settings_SaveConfig", "Settings_Close" };
static const char *const keys_labels[KEYS_ROWS] = {
    "Settings_KeyConfirm", "Settings_KeyBack", "Settings_KeyMenu", "Settings_KeyMenu2", "Settings_KeyMark",
    "Settings_KeyPageUp", "Settings_KeyPageDown", "Settings_OskType", "Settings_OskBksp", "Settings_OskShift",
    "Settings_OskCancel", "Settings_OskToggle", "Settings_OskInsOvr", "Settings_SaveConfig", "Settings_Close" };

#endif /* SETTINGS_TABS_H */
