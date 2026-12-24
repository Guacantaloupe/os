#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char probe_message[] =
    "glibc x86-64 static Linux runtime probe: main PASS\n";

int main(void) {
    char *buffer = malloc(128);
    if (!buffer) return 2;
    int length = snprintf(buffer, 128, "%s", probe_message);
    if (length != (int)(sizeof(probe_message) - 1)) {
        free(buffer);
        return 3;
    }
    ssize_t ignored = write(1, buffer, strlen(buffer));
    ignored = write(2, buffer, strlen(buffer));
    (void)ignored;
    free(buffer);
    return 0;
}
