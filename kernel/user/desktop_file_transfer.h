#ifndef OS_DESKTOP_FILE_TRANSFER_H
#define OS_DESKTOP_FILE_TRANSFER_H

/* Paths must be absolute and normalized. Copy publishes a complete tree using
 * a no-replace rename. A failed cleanup is reported through cleanup_failed. */
int os_file_transfer_copy(const char *source, const char *destination,
                          int *cleanup_failed);
/* Cancellation is checked during copying and before the destination is
 * published. The caller keeps cancel_requested alive until the call returns. */
int os_file_transfer_copy_cancelable(const char *source, const char *destination,
                                     int *cleanup_failed,
                                     const int *cancel_requested);
int os_file_transfer_move(const char *source, const char *destination);
/* Cross-volume moves copy and verify before removing source entries. Once the
 * destination is published, cancellation no longer interrupts source cleanup.
 * source_cleanup_failed reports a published destination with source entries
 * still present. cleanup_failed reports an abandoned copy staging entry. */
int os_file_transfer_move_cancelable(const char *source, const char *destination,
                                     int *cleanup_failed, int *source_cleanup_failed,
                                     const int *cancel_requested);

#endif
