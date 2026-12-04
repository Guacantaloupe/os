#include <abi/os_app.h>

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    (void)os_app_log("Hello from an OS-native application");
    return 0;
}
