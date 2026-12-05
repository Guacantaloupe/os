#ifndef OS_ABI_APP_MANAGER_H
#define OS_ABI_APP_MANAGER_H

#include "ipc.h"
#include "os_app_catalog.h"

#define OS_APP_MANAGER_REQUEST_LABEL 0x4F53415050513121ULL /* OSAPPQ1! */
#define OS_APP_MANAGER_REPLY_LABEL   0x4F53415050523121ULL /* OSAPPR1! */

enum {
    OS_APP_MANAGER_OP_LAUNCH = 1,
    OS_APP_MANAGER_OP_LOOKUP_INSTANCE = 2,
    OS_APP_MANAGER_OP_TERMINATE_INSTANCE = 3,
    OS_APP_MANAGER_OP_LOOKUP_INSTANCE_APP = 4,
    OS_APP_MANAGER_OP_QUERY_EXIT_STATUS = 5,
    OS_APP_MANAGER_OP_TERMINATE_APP_INSTANCES = 6,
    OS_APP_MANAGER_OP_LAUNCH_DATA_HANDLER = 7,
};

enum {
    OS_APP_MANAGER_STATUS_OK = 0,
    OS_APP_MANAGER_STATUS_INVALID = 1,
    OS_APP_MANAGER_STATUS_NOT_FOUND = 2,
    OS_APP_MANAGER_STATUS_UNAVAILABLE = 3,
    OS_APP_MANAGER_STATUS_RUNNING = 4,
    OS_APP_MANAGER_STATUS_EXITED = 5,
};

/* LAUNCH request: data[1]=registered application entry ID,
 *                  data[2]=user-approved requested network capability mask.
 * LOOKUP_INSTANCE request: data[1]=kernel-reported local-socket peer PID,
 *                          data[2]=0.
 * LOOKUP_INSTANCE_APP request: data[1]=kernel-reported local-socket peer PID,
 *                              data[2]=0.
 * QUERY_EXIT_STATUS request: data[1]=opaque App Manager instance ID,
 *                            data[2]=0.
 * TERMINATE_INSTANCE request: data[1]=opaque App Manager instance ID,
 *                              data[2]=0. The manager terminates only a
 *                              process group it launched and still tracks.
 *                              STATUS_OK means termination was accepted;
 *                              thread cleanup may still be in progress.
 * TERMINATE_APP_INSTANCES request: data[1]=registered application entry ID,
 *                                  data[2]=0. Terminates every live instance
 *                                  of that app so revoked runtime rights take
 *                                  effect immediately; NOT_FOUND means none
 *                                  were live.
 * LAUNCH_DATA_HANDLER request: data[1]=registered handler entry ID,
 *                              data[2]=(data type index << 32) | byte length
 *                                (currently limited to one 4096-byte page),
 *                              cap_handle=readable MemoryObject capability
 *                              with CAP_GRANT, transferred with MOVE. The
 *                              handler must declare the "open" action and
 *                              the exact data type at that index. App Manager
 *                              strips grant/write rights and moves a read-only
 *                              capability to the launched process; the
 *                              handler keeps its normal VFS path root.
 * Reply: data[0]=status. Successful LAUNCH replies return the opaque
 * process-instance ID in data[1] and its kernel process-group PID in data[2].
 * Successful LOOKUP_INSTANCE replies return the matching instance ID in
 * data[1] and echo the PID in data[2]. The lookup is for desktop metadata;
 * successful LOOKUP_INSTANCE_APP replies return the matching instance ID in
 * data[1] and its immutable boot-catalog entry ID in data[2]. This identity
 * lookup is for trusted desktop metadata; it does not grant application
 * capabilities.
 * QUERY_EXIT_STATUS returns RUNNING while the tracked group is live, OK when
 * it exited through SYS_THREAD_EXIT_GROUP (data[1]=sign-extended int32 status,
 * data[2]=catalog entry ID), EXITED when the group ended without a normal
 * status, and NOT_FOUND after the bounded 64-instance completion history has
 * evicted the record. This metadata query grants no process control.
 * app IDs, PIDs, and instance IDs are not authority grants. The endpoint
 * capability is the authority to launch from the registered app set, resolve
 * manager-tracked instances, and request termination of those instances. */

#endif
