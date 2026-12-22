#include <assert.h>
#include <stdio.h>
#include "abi/app_manager.h"

int main(void) {
    assert(os_app_manager_installed_entry_id(NULL, 3U) == 0U);
    assert(os_app_manager_installed_entry_id("", 0U) == 0U);
    assert(os_app_manager_installed_entry_id("com.example.app", 15U) ==
           UINT64_C(0x6a9aa7638723a56b));
    assert(os_app_manager_installed_entry_id("org.os.clock", 12U) ==
           UINT64_C(0x51aa92ddd815b02f));
    assert(os_app_manager_installed_entry_id("org.os.clock.extra", 12U) ==
           os_app_manager_installed_entry_id("org.os.clock", 12U));
    puts("PASS stable installed application identities");
    return 0;
}
