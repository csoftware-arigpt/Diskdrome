/* theme.c - colour themes inspired by diskOS Disco! (https://github.com/zmd22/diskos-disco)
 * Palette values are inspired by the diskOS/Disco theme presets.
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 */
#include "app.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Palette pal;
int g_theme = 0;

typedef struct {
    const char *name;
    Palette p;
} ThemeDef;

static const ThemeDef themes[] = {
    { "Dunkel", {
        .bg = 0x0D0D0D, .surface = 0x1A1A1A, .raised = 0x2A2A2A,
        .text = 0xFFFFFF, .text2 = 0xB3B3B3, .muted = 0xA7A7A7,
        .accent = 0xF28A32, .on_accent = 0x17181A, .border = 0x242424,
        .danger = 0xE5484D, .success = 0x46A758, .track = 0x2A2A2A,
        .selected = 0x2A2A2A, .scrim = 0x000000 } },
    { "Disco", {
        .bg = 0x05070A, .surface = 0x10151B, .raised = 0x1E252E,
        .text = 0xFFFFFF, .text2 = 0xB8C2CC, .muted = 0x9AA3AD,
        .accent = 0x4AD8FF, .on_accent = 0x05070A, .border = 0x1E252E,
        .danger = 0xFF5C5C, .success = 0x4CD97B, .track = 0x3A424C,
        .selected = 0x1E252E, .scrim = 0x000000 } },
    { "Zune", {
        .bg = 0x000000, .surface = 0x111111, .raised = 0x1C1C1C,
        .text = 0xFFFFFF, .text2 = 0xC8C8C8, .muted = 0x9A9A9A,
        .accent = 0xFF6A00, .on_accent = 0x000000, .border = 0x242424,
        .danger = 0xFF5C5C, .success = 0x4CD97B, .track = 0x2E2E2E,
        .selected = 0x222222, .scrim = 0x000000 } },
    { "Braun 2.0", {
        .bg = 0xEFEDE8, .surface = 0xFFFFFF, .raised = 0xE4E1DA,
        .text = 0x2B2F36, .text2 = 0x4B5260, .muted = 0x5B616D,
        .accent = 0xE85A16, .on_accent = 0xFFFFFF, .border = 0xD6D2C9,
        .danger = 0xC4121E, .success = 0x1B7A34, .track = 0xD6D2C9,
        .selected = 0xE4E1DA, .scrim = 0x000000 } },
    { "Braun", {
        .bg = 0x1A1A1A, .surface = 0x242424, .raised = 0x303030,
        .text = 0xF5F2EC, .text2 = 0xC8C4BC, .muted = 0x9A958C,
        .accent = 0xEF6A24, .on_accent = 0x1A1A1A, .border = 0x303030,
        .danger = 0xE5484D, .success = 0x4CD97B, .track = 0x3A3A3A,
        .selected = 0x303030, .scrim = 0x000000 } },
    { "Ring", {
        .bg = 0x1C1F22, .surface = 0x2A2F34, .raised = 0x353B41,
        .text = 0xF2F4F6, .text2 = 0xB8C0C8, .muted = 0x8E979F,
        .accent = 0x4AD8FF, .on_accent = 0x101418, .border = 0x2A2F34,
        .danger = 0xFF5C5C, .success = 0x4CD97B, .track = 0x40474E,
        .selected = 0x353B41, .scrim = 0x000000 } },
    { "Stone Dark", {
        .bg = 0x1C1F22, .surface = 0x2A2F34, .raised = 0x353B41,
        .text = 0xFFFFFF, .text2 = 0xC2C9D0, .muted = 0x9099A2,
        .accent = 0xE8A33D, .on_accent = 0x1C1F22, .border = 0x2A2F34,
        .danger = 0xFF5C5C, .success = 0x4CD97B, .track = 0x40474E,
        .selected = 0x353B41, .scrim = 0x000000 } },
    { "Stone Light", {
        .bg = 0xEFEDE8, .surface = 0xFFFFFF, .raised = 0xE4E1DA,
        .text = 0x2B2F36, .text2 = 0x4B5260, .muted = 0x5B616D,
        .accent = 0xBA5538, .on_accent = 0xFFFFFF, .border = 0xE4E1DA,
        .danger = 0xC4121E, .success = 0x1B7A34, .track = 0xD6D2C9,
        .selected = 0xE4E1DA, .scrim = 0x000000 } },
    { "Squash", {
        .bg = 0x202124, .surface = 0x2A2B2E, .raised = 0x343538,
        .text = 0xFAFAF7, .text2 = 0xC9C7C1, .muted = 0xA8A7A0,
        .accent = 0xF28A32, .on_accent = 0x17181A, .border = 0x505154,
        .danger = 0xE5484D, .success = 0x4CD97B, .track = 0x505154,
        .selected = 0x493628, .scrim = 0x000000 } },
    { "Squash Light", {
        .bg = 0xF3F0E8, .surface = 0xE8E4DC, .raised = 0xDEDAD2,
        .text = 0x17181A, .text2 = 0x51504B, .muted = 0x62605A,
        .accent = 0xB84C0C, .on_accent = 0xFFFFFF, .border = 0xC75B17,
        .danger = 0xC4121E, .success = 0x1B7A34, .track = 0xC9C5BD,
        .selected = 0xF0D8C3, .scrim = 0x000000 } },
    { "Null", {
        .bg = 0x000000, .surface = 0x0A0A0A, .raised = 0x161616,
        .text = 0xFFFFFF, .text2 = 0xBFBFBF, .muted = 0x808080,
        .accent = 0xFFFFFF, .on_accent = 0x000000, .border = 0x222222,
        .danger = 0xFF4D4D, .success = 0x4CD97B, .track = 0x222222,
        .selected = 0x1A1A1A, .scrim = 0x000000 } },
    { "Graphite", {
        .bg = 0xC8CDB8, .surface = 0xD8DCC8, .raised = 0xB0B6A0,
        .text = 0x1E241E, .text2 = 0x384038, .muted = 0x4E564E,
        .accent = 0x9A5B00, .on_accent = 0xF8F4E6, .border = 0x7A8270,
        .danger = 0xA02020, .success = 0x206020, .track = 0x8A927C,
        .selected = 0xB8BEA8, .scrim = 0x000000 } },
    { "Classic", {
        .bg = 0xE8E6DE, .surface = 0xF2F0E8, .raised = 0xDAD8D0,
        .text = 0x1A1A1A, .text2 = 0x3A3A3A, .muted = 0x5A5A5A,
        .accent = 0x1E5AA8, .on_accent = 0xFFFFFF, .border = 0xC8C6BE,
        .danger = 0xB02020, .success = 0x206020, .track = 0xD0CEC6,
        .selected = 0xD8D4C8, .scrim = 0x000000 } },
};

int theme_count(void) { return (int)(sizeof(themes) / sizeof(themes[0])); }

const char *theme_name(int i) {
    if (i < 0 || i >= theme_count()) i = 0;
    return themes[i].name;
}

void theme_get(int i, Palette *out) {
    if (i < 0 || i >= theme_count()) i = 0;
    if (out) *out = themes[i].p;
}

void theme_apply(int i) {
    if (i < 0 || i >= theme_count()) i = 0;
    g_theme = i;
    pal = themes[i].p;
}

void theme_load(void) {
    mkdir_p(APP_ROOT);
    int idx = 0;
    char *d = read_file(THEME_PATH, NULL);
    if (d) { idx = atoi(d); free(d); }
    theme_apply(idx);
}

void theme_save(int i) {
    if (i < 0 || i >= theme_count()) i = 0;
    theme_apply(i);
    mkdir_p(APP_ROOT);
    char b[32];
    int n = snprintf(b, sizeof b, "%d\n", i);
    write_file_atomic(THEME_PATH, b, (size_t)n);
}
