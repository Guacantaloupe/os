#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

static volatile _Thread_local unsigned int tls_probe = 0xA64C0DEU;

int main(int argc, char **argv) {
    static const char entered[] = "AArch64 mlibc main entered\n";
    static const char bad_argc[] = "AArch64 mlibc argc/argv FAIL\n";
    static const char bad_tls[] = "AArch64 mlibc TLS FAIL\n";
    static const char bad_mmap[] = "AArch64 mlibc file mmap FAIL\n";
    static const char passed[] =
        "AArch64 static mlibc TLS + private file mmap PASS\n";
    (void)write(STDOUT_FILENO, entered, sizeof(entered) - 1);
    if (argc != 1 || !argv || !argv[0]) {
        (void)write(STDOUT_FILENO, bad_argc, sizeof(bad_argc) - 1);
        return 1;
    }
    if (tls_probe != 0xA64C0DEU) {
        (void)write(STDOUT_FILENO, bad_tls, sizeof(bad_tls) - 1);
        return 1;
    }
    int fd = open("/lib/libc.so", O_RDONLY);
    unsigned char first = 0, second = 0;
    if (fd < 0 || read(fd, &first, 1) != 1 || first != 0x7f) {
        (void)write(STDOUT_FILENO, bad_mmap, sizeof(bad_mmap) - 1);
        return 1;
    }
    const unsigned char *mapped = mmap(0, 4096, PROT_READ, MAP_PRIVATE,
                                       fd, 0);
    int mmap_ok = mapped != MAP_FAILED && mapped[0] == 0x7f &&
                  mapped[1] == 'E' && mapped[2] == 'L' && mapped[3] == 'F' &&
                  read(fd, &second, 1) == 1 && second == 'E';
    if (mapped != MAP_FAILED) (void)munmap((void *)mapped, 4096);
    (void)close(fd);
    if (!mmap_ok) {
        (void)write(STDOUT_FILENO, bad_mmap, sizeof(bad_mmap) - 1);
        return 1;
    }
    (void)write(STDOUT_FILENO, passed, sizeof(passed) - 1);
    return 0;
}
