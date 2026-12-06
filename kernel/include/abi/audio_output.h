#ifndef OS_ABI_AUDIO_OUTPUT_H
#define OS_ABI_AUDIO_OUTPUT_H

#include <stdint.h>
#include "syscall.h"

/* Private service ABI between the OS audio server and a hardware output
 * driver. The endpoint is installed only in the trusted audio server; it is
 * never a general application device handle. Samples are interleaved stereo
 * signed 16-bit little-endian frames at 48 kHz. */
#define OS_AUDIO_OUTPUT_ABI_VERSION 1U
#define OS_AUDIO_OUTPUT_REQUEST_LABEL 0x4F534155444F0100ULL
#define OS_AUDIO_OUTPUT_REPLY_LABEL   0x4F534155444F0101ULL
#define OS_AUDIO_OUTPUT_MAX_FRAMES 4096U
#define OS_AUDIO_OUTPUT_RATE_HZ 48000U
#define OS_AUDIO_OUTPUT_CHANNELS 2U
#define OS_AUDIO_OUTPUT_FRAME_BYTES 4U
#define OS_AUDIO_OUTPUT_CALL_TIMEOUT_TICKS 1200ULL

enum {
    OS_AUDIO_OUTPUT_OP_INFO = 1U,
    OS_AUDIO_OUTPUT_OP_WRITE_PCM = 2U,
};

enum {
    OS_AUDIO_OUTPUT_STATUS_OK = 0,
    OS_AUDIO_OUTPUT_STATUS_ERROR = -1,
    OS_AUDIO_OUTPUT_STATUS_UNSUPPORTED = -2,
    OS_AUDIO_OUTPUT_STATUS_INVALID = -3,
    OS_AUDIO_OUTPUT_STATUS_NOT_READY = -4,
    OS_AUDIO_OUTPUT_STATUS_IO_ERROR = -5,
};

/* All messages use OS_AUDIO_OUTPUT_{REQUEST,REPLY}_LABEL.
 *
 * INFO request: no capability, data[0]=OP_INFO, data[1]=data[2]=0.
 * INFO reply: data[0]=status, data[1]=maximum frames per write,
 * data[2]=(rate_hz << 32) | (channels << 16) | frame_bytes.
 *
 * WRITE_PCM request: exactly one IPC_CAP_PRESENT, CAP_READ MemoryObject;
 * data[0]=OP_WRITE_PCM, data[1]=frame count in [1, MAX_FRAMES], data[2]=opaque
 * caller sequence echoed by the reply. The capability must contain at least
 * frame_count * FRAME_BYTES bytes; the current service also rejects objects
 * larger than 32 pages. The service copies the data before replying
 * and applies backpressure until the device completes the period.
 * WRITE_PCM reply: data[0]=status, data[1]=completed frame count on success,
 * data[2]=the echoed sequence. Reserved message fields must be zero.
 *
 * INFO OK means the service completed initialization and neither fault flag is
 * set; this service has no separate capability-detection/probe reply. A write
 * additionally requires the stream to be running. A successful WRITE_PCM means
 * the device completed the TX descriptor and reported VIRTIO_SND_S_OK; it is
 * not proof that the host audio backend was audible. After a queue or device
 * protocol fault the service stops answering OK and does not reuse the
 * outstanding descriptor. */

#endif
