#ifndef OS_LINUX_SCM_RIGHTS_SMOKE_H
#define OS_LINUX_SCM_RIGHTS_SMOKE_H

#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

static int linux_scm_pipe_rights_smoke(void) {
    int transport[2] = {-1, -1}, pipe_fds[2] = {-1, -1};
    int received = -1, ok = 0;
    union { struct cmsghdr align; unsigned char bytes[CMSG_SPACE(sizeof(int))]; }
        outgoing = {0}, incoming = {0};
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, transport) != 0 ||
        pipe2(pipe_fds, O_CLOEXEC | O_NONBLOCK) != 0) goto done;
    char byte = 'x', result = 0;
    struct iovec send_iov = {&byte, 1}, recv_iov = {&result, 1};
    struct msghdr send_msg = {0}, recv_msg = {0};
    send_msg.msg_iov = &send_iov;
    send_msg.msg_iovlen = 1;
    send_msg.msg_control = outgoing.bytes;
    send_msg.msg_controllen = sizeof(outgoing.bytes);
    struct cmsghdr *cmsg = CMSG_FIRSTHDR(&send_msg);
    if (!cmsg) goto done;
    cmsg->cmsg_level = SOL_SOCKET;
    cmsg->cmsg_type = SCM_RIGHTS;
    cmsg->cmsg_len = CMSG_LEN(sizeof(int));
    *(int *)CMSG_DATA(cmsg) = pipe_fds[1];
    if (sendmsg(transport[0], &send_msg, 0) != 1) goto done;
    close(pipe_fds[1]);
    pipe_fds[1] = -1;
    recv_msg.msg_iov = &recv_iov;
    recv_msg.msg_iovlen = 1;
    recv_msg.msg_control = incoming.bytes;
    recv_msg.msg_controllen = sizeof(incoming.bytes);
    if (recvmsg(transport[1], &recv_msg, MSG_CMSG_CLOEXEC) != 1 ||
        result != byte || (recv_msg.msg_flags & MSG_CTRUNC)) goto done;
    cmsg = CMSG_FIRSTHDR(&recv_msg);
    if (!cmsg || cmsg->cmsg_level != SOL_SOCKET || cmsg->cmsg_type != SCM_RIGHTS ||
        cmsg->cmsg_len != CMSG_LEN(sizeof(int))) goto done;
    received = *(int *)CMSG_DATA(cmsg);
    if (fcntl(received, F_GETFD) != FD_CLOEXEC || write(received, "P", 1) != 1)
        goto done;
    struct pollfd ready = {.fd = pipe_fds[0], .events = POLLIN};
    if (poll(&ready, 1, 1000) != 1 || read(pipe_fds[0], &result, 1) != 1 || result != 'P')
        goto done;
    close(received);
    received = -1;
    ready.revents = 0;
    if (poll(&ready, 1, 1000) != 1 || read(pipe_fds[0], &result, 1) != 0) goto done;
    ok = 1;
done:
    if (received >= 0) close(received);
    for (int i = 0; i < 2; ++i) {
        if (pipe_fds[i] >= 0) close(pipe_fds[i]);
        if (transport[i] >= 0) close(transport[i]);
    }
    return ok;
}

static int linux_scm_rights_smoke(void) {
    enum { max_fds = 253 };
    union {
        struct cmsghdr align;
        unsigned char bytes[CMSG_SPACE(max_fds * sizeof(int))];
    } outgoing, incoming;
    int sockets[2] = {-1, -1};
    int source = -1, ok = 0;
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) != 0) goto done;
    source = memfd_create("scm-rights-smoke", MFD_CLOEXEC);
    if (source < 0 || write(source, "R", 1) != 1 || lseek(source, 0, SEEK_SET) != 0)
        goto done;

    const int counts[] = {1, 28, max_fds};
    for (unsigned int test = 0; test < sizeof(counts) / sizeof(counts[0]); ++test) {
        int count = counts[test];
        char byte = 'x', received_byte = 0;
        struct iovec send_iov = {&byte, 1}, recv_iov = {&received_byte, 1};
        memset(&outgoing, 0, sizeof(outgoing));
        memset(&incoming, 0, sizeof(incoming));
        struct msghdr send_msg = {0}, recv_msg = {0};
        send_msg.msg_iov = &send_iov;
        send_msg.msg_iovlen = 1;
        send_msg.msg_control = outgoing.bytes;
        send_msg.msg_controllen = CMSG_SPACE(count * sizeof(int));
        struct cmsghdr *cmsg = CMSG_FIRSTHDR(&send_msg);
        if (!cmsg) goto done;
        cmsg->cmsg_level = SOL_SOCKET;
        cmsg->cmsg_type = SCM_RIGHTS;
        cmsg->cmsg_len = CMSG_LEN(count * sizeof(int));
        int *fds = (int *)CMSG_DATA(cmsg);
        for (int i = 0; i < count; ++i) fds[i] = source;
        if (sendmsg(sockets[0], &send_msg, 0) != 1) goto done;

        recv_msg.msg_iov = &recv_iov;
        recv_msg.msg_iovlen = 1;
        recv_msg.msg_control = incoming.bytes;
        /* Linux permits an unpadded CMSG_LEN buffer for the final message. */
        recv_msg.msg_controllen = CMSG_LEN(count * sizeof(int));
        if (recvmsg(sockets[1], &recv_msg, MSG_CMSG_CLOEXEC) != 1 ||
            received_byte != byte || (recv_msg.msg_flags & MSG_CTRUNC))
            goto done;
        cmsg = CMSG_FIRSTHDR(&recv_msg);
        if (!cmsg || cmsg->cmsg_level != SOL_SOCKET ||
            cmsg->cmsg_type != SCM_RIGHTS ||
            cmsg->cmsg_len != CMSG_LEN(count * sizeof(int))) goto done;
        fds = (int *)CMSG_DATA(cmsg);
        int valid = 1;
        for (int i = 0; i < count; ++i) {
            if (fcntl(fds[i], F_GETFD) != FD_CLOEXEC) valid = 0;
            if (i == 0) {
                char value = 0;
                if (read(fds[i], &value, 1) != 1 || value != 'R' ||
                    lseek(source, 0, SEEK_SET) != 0) valid = 0;
            }
            if (close(fds[i]) != 0) valid = 0;
        }
        if (!valid) goto done;
    }
    ok = linux_scm_pipe_rights_smoke();
done:
    if (source >= 0) close(source);
    if (sockets[0] >= 0) close(sockets[0]);
    if (sockets[1] >= 0) close(sockets[1]);
    return ok;
}

#endif
