#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../kernel/user/os_shell_font.h"
#include "../kernel/user/os_ui_font.h"

int main(void) {
    uint32_t guarded[64U * 24U + 2U];
    const uint32_t background = 0xff18202aU;
    for (size_t i = 0; i < sizeof(guarded) / sizeof(guarded[0]); ++i)
        guarded[i] = background;
    assert(os_shell_font_measure("WWW") > os_shell_font_measure("iii"));
    assert(os_shell_font_measure("\xc3\xa9") == os_shell_font_glyph(0xe9U)->advance);
    assert(os_shell_font_measure("\xe4\xb8\xad") == os_shell_font_measure("?"));
    const unsigned char *p = (const unsigned char *)"\xc3\xa9\xe4\xb8\xad";
    assert(os_shell_font_next(&p) == 0xe9U);
    assert(os_shell_font_next(&p) == 0x4e2dU && !*p);
    const unsigned char malformed[] = {0xe2, 0, 0};
    p = malformed;
    assert(os_shell_font_next(&p) == '?' && !*p);
    os_shell_font_draw(guarded + 1, 64, 24, "Window", 0, 0, 64, 0xffffffffU);
    size_t changed = 0;
    for (size_t i = 1; i <= 64U * 24U; ++i) changed += guarded[i] != background;
    assert(changed > 50U);
    os_shell_font_draw(guarded + 1, 64, 24, "Clipped", -15, -10, 24, 0xff00ff00U);
    os_shell_font_draw(guarded + 1, 64, 24, "Clipped", 60, 20, 40, 0xff00ff00U);
    os_ui_font_draw(guarded + 1, 64, 24, "Files\nCaf\xc3\xa9", 1, 0, 60,
                    0xffe0e0e0U, 0);
    os_ui_font_draw(guarded + 1, 64, 24, "Window names wrap", 58, 18, 64,
                    0xffffffffU, 1);
    os_ui_font_draw(guarded + 1, 64, 24, "Invalid bounds", 0, 0, 70,
                    0xffffffffU, 0);
    os_ui_font_centered(guarded + 1, 64, 24, "12:34", 0, 0xffffffffU, 2);
    os_ui_font_centered(guarded + 1, 64, 24, "Clipped", 20, 0xff00ff00U, 3);
    os_ui_font_centered(guarded + 1, 64, 24, "Invalid", 0, 0xffffffffU, 0);
    assert(guarded[0] == background && guarded[64U * 24U + 1U] == background);
    puts("OS shell font tests PASS");
    return 0;
}
