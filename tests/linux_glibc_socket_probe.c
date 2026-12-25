#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

/* Dynamic glibc probe for Linux AF_UNIX pathname socket nodes. */

static void write_line(const char *text, size_t length) {
    while (length) {
        ssize_t written = write(1, text, length);
        if (written <= 0) break;
        text += (size_t)written;
        length -= (size_t)written;
    }
}

static void marker(const char *text) {
    write_line(text, strlen(text));
    struct timespec pause = { .tv_sec = 0, .tv_nsec = 30000000L };
    (void)nanosleep(&pause, NULL);
}

static void fail_where(const char *where, int error) {
    char line[256];
    int length = snprintf(line, sizeof(line),
                          "glibc socket probe: FAIL at %s errno=%d\n",
                          where, error);
    if (length > 0) write_line(line, (size_t)length);
    _exit(1);
}

static int make_dir(const char *path, mode_t mode) {
    if (mkdir(path, mode) == 0) return 0;
    if (errno != EEXIST) return -1;
    struct stat info;
    if (stat(path, &info) != 0 || !S_ISDIR(info.st_mode)) return -1;
    return 0;
}

static int bind_unix(int fd, const char *name) {
    struct sockaddr_un address;
    size_t name_length = strlen(name);
    if (!name_length || name_length + 1 > sizeof(address.sun_path)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path, name, name_length + 1);
    socklen_t length = (socklen_t)(offsetof(struct sockaddr_un, sun_path) +
                                   name_length + 1);
    return bind(fd, (struct sockaddr *)&address, length);
}

static int connect_unix(const char *name) {
    struct sockaddr_un address;
    size_t name_length = strlen(name);
    if (!name_length || name_length + 1 > sizeof(address.sun_path)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path, name, name_length + 1);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    socklen_t length = (socklen_t)(offsetof(struct sockaddr_un, sun_path) +
                                   name_length + 1);
    if (connect(fd, (struct sockaddr *)&address, length) != 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}

static ssize_t send_rights_message(int socket_fd, const int *fds, int count) {
    if (count <= 0 || count > 3) {
        errno = EINVAL;
        return -1;
    }
    struct msghdr message;
    struct iovec vector;
    char byte = 'F';
    char control[CMSG_SPACE(sizeof(int) * 3)];
    memset(&message, 0, sizeof(message));
    memset(control, 0, sizeof(control));
    vector.iov_base = &byte;
    vector.iov_len = 1;
    message.msg_iov = &vector;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = CMSG_SPACE(sizeof(int) * (size_t)count);
    struct cmsghdr *header = CMSG_FIRSTHDR(&message);
    header->cmsg_level = SOL_SOCKET;
    header->cmsg_type = SCM_RIGHTS;
    header->cmsg_len = CMSG_LEN(sizeof(int) * (size_t)count);
    memcpy(CMSG_DATA(header), fds, sizeof(int) * (size_t)count);
    return sendmsg(socket_fd, &message, 0);
}

static int receive_rights_message(int socket_fd, int *fds, int capacity) {
    struct msghdr message;
    struct iovec vector;
    char byte;
    char control[CMSG_SPACE(sizeof(int) * 3)];
    memset(&message, 0, sizeof(message));
    memset(control, 0, sizeof(control));
    vector.iov_base = &byte;
    vector.iov_len = 1;
    message.msg_iov = &vector;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof(control);
    if (recvmsg(socket_fd, &message, 0) <= 0) return -1;
    int count = 0;
    for (struct cmsghdr *header = CMSG_FIRSTHDR(&message); header;
         header = CMSG_NXTHDR(&message, header)) {
        if (header->cmsg_level != SOL_SOCKET ||
            header->cmsg_type != SCM_RIGHTS) continue;
        int entries = (int)((header->cmsg_len - CMSG_LEN(0)) / sizeof(int));
        if (entries > capacity - count) entries = capacity - count;
        memcpy(fds + count, CMSG_DATA(header),
               sizeof(int) * (size_t)entries);
        count += entries;
    }
    return count;
}

static int same_identity(const struct stat *a, const struct stat *b) {
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino &&
           (a->st_mode & S_IFMT) == (b->st_mode & S_IFMT);
}

static void print_stat(const char *label, const struct stat *info) {
    char line[256];
    int length = snprintf(line, sizeof(line),
                          "glibc socket probe: %s st_dev=%llu st_ino=%llu "
                          "mode=%06llo uid=%llu\n",
                          label,
                          (unsigned long long)info->st_dev,
                          (unsigned long long)info->st_ino,
                          (unsigned long long)(info->st_mode & 0177777U),
                          (unsigned long long)info->st_uid);
    if (length > 0) write_line(line, (size_t)length);
}

static void check_node(const char *path, const char *label) {
    struct stat link_info;
    struct stat path_info;
    if (lstat(path, &link_info) != 0)
        fail_where(label, errno);
    if (stat(path, &path_info) != 0)
        fail_where(label, errno);
    print_stat(label, &link_info);
    if (!S_ISSOCK(link_info.st_mode) || !S_ISSOCK(path_info.st_mode))
        fail_where(label, 0);
    if (link_info.st_uid != getuid() || path_info.st_uid != getuid())
        fail_where(label, EPERM);
    if (!same_identity(&link_info, &path_info))
        fail_where(label, 0);
}

static int round_trip(int listener, const char *connect_name, const char *label) {
    int client = connect_unix(connect_name);
    if (client < 0) fail_where(label, errno);
    int accepted = accept(listener, NULL, NULL);
    if (accepted < 0) {
        int saved = errno;
        close(client);
        fail_where(label, saved);
    }
    char sent = 'W';
    char received = 0;
    if (send(client, &sent, 1, 0) != 1) fail_where(label, errno);
    if (recv(accepted, &received, 1, 0) != 1 || received != sent)
        fail_where(label, errno);
    close(accepted);
    close(client);
    return 0;
}

int main(void) {
    marker("glibc socket probe: starting\n");

    if (make_dir("/tmp", 0700) != 0)
        fail_where("mkdir /tmp", errno);
    char base[128];
    char socket_path[192];
    char absolute_path[256];
    char close_path[192];
    int base_length = snprintf(base, sizeof(base),
                               "/tmp/socket-node-%d", (int)getpid());
    if (base_length <= 0 || (size_t)base_length >= sizeof(base))
        fail_where("format base", ENAMETOOLONG);
    if (make_dir(base, 0700) != 0)
        fail_where("mkdir base", errno);
    if (chdir(base) != 0)
        fail_where("chdir base", errno);

    int listener = socket(AF_UNIX, SOCK_STREAM, 0);
    if (listener < 0) fail_where("socket listener", errno);
    if (bind_unix(listener, "socket") != 0)
        fail_where("bind relative socket", errno);
    if (listen(listener, 4) != 0)
        fail_where("listen", errno);
    marker("glibc socket probe: bind/listen relative PASS\n");

    check_node("socket", "lstat/stat relative socket");
    marker("glibc socket probe: bind lstat/stat S_IFSOCK owner PASS\n");

    if (chmod("socket", 0600) != 0)
        fail_where("chmod socket", errno);
    struct stat mode_info;
    if (lstat("socket", &mode_info) != 0)
        fail_where("lstat after chmod", errno);
    if ((mode_info.st_mode & 0777) != 0600)
        fail_where("socket chmod mode", 0);
    marker("glibc socket probe: socket chmod 0600 PASS\n");

    if (round_trip(listener, "socket", "relative connect") != 0)
        fail_where("relative connect", errno);
    marker("glibc socket probe: in-memory connect/accept PASS\n");

    int absolute_length = snprintf(absolute_path, sizeof(absolute_path),
                                   "%s/socket", base);
    if (absolute_length <= 0 ||
        (size_t)absolute_length >= sizeof(absolute_path))
        fail_where("format absolute path", ENAMETOOLONG);
    if (round_trip(listener, absolute_path, "absolute connect") != 0)
        fail_where("absolute connect", errno);
    marker("glibc socket probe: absolute connect to relative bind PASS\n");

    if (unlink("socket") != 0)
        fail_where("unlink socket", errno);
    if (lstat("socket", &mode_info) == 0 || errno != ENOENT)
        fail_where("lstat after unlink", errno);
    int after_unlink = connect_unix("socket");
    if (after_unlink >= 0) {
        close(after_unlink);
        fail_where("connect after unlink", 0);
    }
    marker("glibc socket probe: unlink removes node and connect rejected PASS\n");

    int rebind = socket(AF_UNIX, SOCK_STREAM, 0);
    if (rebind < 0) fail_where("socket rebind", errno);
    if (bind_unix(rebind, "socket") != 0)
        fail_where("rebind after unlink", errno);
    if (listen(rebind, 1) != 0)
        fail_where("listen rebind", errno);
    check_node("socket", "lstat/stat rebind socket");
    marker("glibc socket probe: rebind after unlink PASS\n");
    if (unlink("socket") != 0)
        fail_where("unlink rebind socket", errno);
    close(rebind);
    close(listener);

    int close_listener = socket(AF_UNIX, SOCK_STREAM, 0);
    if (close_listener < 0) fail_where("socket close listener", errno);
    int close_length = snprintf(close_path, sizeof(close_path),
                                "socket-close-%d", (int)getpid());
    if (close_length <= 0 || (size_t)close_length >= sizeof(close_path))
        fail_where("format close path", ENAMETOOLONG);
    if (bind_unix(close_listener, close_path) != 0)
        fail_where("bind close socket", errno);
    if (listen(close_listener, 1) != 0)
        fail_where("listen close socket", errno);
    check_node(close_path, "lstat/stat close socket");
    close(close_listener);
    if (lstat(close_path, &mode_info) == 0 || errno != ENOENT)
        fail_where("lstat after close", errno);
    marker("glibc socket probe: close removes node PASS\n");

    int absolute_listener = socket(AF_UNIX, SOCK_STREAM, 0);
    if (absolute_listener < 0) fail_where("socket absolute listener", errno);
    char absolute_socket[256];
    int absolute_socket_length = snprintf(absolute_socket,
                                          sizeof(absolute_socket),
                                          "%s/absolute-%d.sock", base,
                                          (int)getpid());
    if (absolute_socket_length <= 0 ||
        (size_t)absolute_socket_length >= sizeof(absolute_socket))
        fail_where("format absolute socket", ENAMETOOLONG);
    if (bind_unix(absolute_listener, absolute_socket) != 0)
        fail_where("bind absolute socket", errno);
    if (listen(absolute_listener, 1) != 0)
        fail_where("listen absolute socket", errno);
    check_node(absolute_socket, "lstat/stat absolute socket");
    if (round_trip(absolute_listener, absolute_socket, "absolute bind") != 0)
        fail_where("absolute bind connect", errno);
    if (unlink(absolute_socket) != 0)
        fail_where("unlink absolute socket", errno);
    if (lstat(absolute_socket, &mode_info) == 0 || errno != ENOENT)
        fail_where("lstat after absolute unlink", errno);
    close(absolute_listener);
    marker("glibc socket probe: absolute bind/lstat/connect/unlink PASS\n");

    /* SCM_RIGHTS of console-only stdio fds 0/1/2. Wine passes these to the
     * server during startup; the receiver must get a console character file
     * description rather than EBADF. */
    int stream[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, stream) != 0)
        fail_where("socketpair stdio rights", errno);
    int stdio_fds[3] = { 0, 1, 2 };
    if (send_rights_message(stream[0], stdio_fds, 3) != 1)
        fail_where("sendmsg stdio SCM_RIGHTS", errno);
    int transferred[3] = { -1, -1, -1 };
    if (receive_rights_message(stream[1], transferred, 3) != 3)
        fail_where("recvmsg stdio SCM_RIGHTS", errno);
    for (int i = 0; i < 3; ++i) {
        struct stat info;
        if (fstat(transferred[i], &info) != 0)
            fail_where("fstat transferred stdio", errno);
        if (!S_ISCHR(info.st_mode) || (info.st_mode & 0777) != 0620)
            fail_where("transferred stdio mode", 0);
    }
    const char *console_write =
        "glibc socket probe: SCM_RIGHTS stdio write PASS\n";
    if (write(transferred[1], console_write, strlen(console_write)) !=
        (ssize_t)strlen(console_write))
        fail_where("write transferred stdout", errno);
    char eof_byte;
    if (read(transferred[0], &eof_byte, 1) < 0)
        fail_where("read transferred stdin", errno);
    marker("glibc socket probe: SCM_RIGHTS stdio 0/1/2 PASS\n");

    int invalid_fd = 900;
    errno = 0;
    if (send_rights_message(stream[0], &invalid_fd, 1) != -1 ||
        errno != EBADF)
        fail_where("SCM_RIGHTS invalid fd not EBADF", errno);
    marker("glibc socket probe: SCM_RIGHTS invalid fd EBADF PASS\n");
    for (int i = 0; i < 3; ++i) close(transferred[i]);
    close(stream[0]);
    close(stream[1]);

    /* A connected AF_UNIX socket fd must transfer as a socket description.
     * Wine's process creation sends the child's socketpair end this way. */
    int child_pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, child_pair) != 0)
        fail_where("socketpair transmitted socket", errno);
    int carrier[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, carrier) != 0)
        fail_where("socketpair carrier socket", errno);
    int sent_socket = child_pair[0];
    if (send_rights_message(carrier[0], &sent_socket, 1) != 1)
        fail_where("sendmsg socket SCM_RIGHTS", errno);
    int received_socket = -1;
    if (receive_rights_message(carrier[1], &received_socket, 1) != 1)
        fail_where("recvmsg socket SCM_RIGHTS", errno);
    char socket_byte = 'S';
    if (write(child_pair[1], &socket_byte, 1) != 1)
        fail_where("write transmitted socket peer", errno);
    char received_byte = 0;
    if (read(received_socket, &received_byte, 1) != 1 ||
        received_byte != socket_byte)
        fail_where("read transferred socket", errno);
    marker("glibc socket probe: SCM_RIGHTS socket fd PASS\n");
    close(received_socket);
    close(child_pair[0]);
    close(child_pair[1]);
    close(carrier[0]);
    close(carrier[1]);

    /* Directory fds also travel through SCM_RIGHTS: Wine forwards a prefix /
     * cwd directory description to its server during process startup. */
    int dir_fd = open(".", O_RDONLY | O_DIRECTORY);
    if (dir_fd < 0) fail_where("open directory for SCM_RIGHTS", errno);
    int dir_carrier[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, dir_carrier) != 0)
        fail_where("socketpair transmitted directory", errno);
    if (send_rights_message(dir_carrier[0], &dir_fd, 1) != 1)
        fail_where("sendmsg directory SCM_RIGHTS", errno);
    int received_dir = -1;
    if (receive_rights_message(dir_carrier[1], &received_dir, 1) != 1)
        fail_where("recvmsg directory SCM_RIGHTS", errno);
    struct stat dir_identity;
    struct stat dir_expected;
    if (fstat(received_dir, &dir_identity) != 0)
        fail_where("fstat transferred directory", errno);
    if (stat(".", &dir_expected) != 0)
        fail_where("stat cwd directory", errno);
    if (!S_ISDIR(dir_identity.st_mode) ||
        !same_identity(&dir_identity, &dir_expected))
        fail_where("transferred directory identity", 0);
    struct stat dir_dot;
    if (fstatat(received_dir, ".", &dir_dot, 0) != 0)
        fail_where("fstatat transferred directory", errno);
    if (!same_identity(&dir_dot, &dir_expected))
        fail_where("fstatat transferred directory identity", 0);
    marker("glibc socket probe: SCM_RIGHTS directory fd PASS\n");
    close(received_dir);
    close(dir_fd);
    close(dir_carrier[0]);
    close(dir_carrier[1]);

    /* /dev/null must remain the existing S_IFCHR 0666 discard/EOF node. */
    struct stat null_info;
    if (stat("/dev/null", &null_info) != 0)
        fail_where("stat /dev/null", errno);
    if (!S_ISCHR(null_info.st_mode) || (null_info.st_mode & 0777) != 0666)
        fail_where("/dev/null mode", 0);
    int null_fd = open("/dev/null", O_RDWR);
    if (null_fd < 0) fail_where("open /dev/null", errno);
    char null_byte = 'N';
    if (write(null_fd, &null_byte, 1) != 1)
        fail_where("write /dev/null", errno);
    if (read(null_fd, &null_byte, 1) != 0)
        fail_where("read /dev/null not EOF", errno);
    close(null_fd);
    marker("glibc socket probe: /dev/null unchanged PASS\n");

    (void)chdir("/");
    (void)rmdir(base);
    marker("glibc socket probe: PASS\n");
    return 0;
}
