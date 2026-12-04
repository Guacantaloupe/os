#ifndef KERNEL_LWIPOPTS_H
#define KERNEL_LWIPOPTS_H

/* Scheduler-backed TCP/IP service. Socket/netconn APIs run through tcpip. */
#define NO_SYS                          0
#define LWIP_TIMERS                     1
#define LWIP_SOCKET                     1
#define LWIP_NETCONN                    1
#define LWIP_TCPIP_CORE_LOCKING         0
#define SYS_LIGHTWEIGHT_PROT            0 /* APIs are serialized by tcpip messages. */
#define LWIP_PROVIDE_ERRNO              1
#define LWIP_IPV4                       1
#define LWIP_IPV6                       0
#define LWIP_NETIF_LOOPBACK             1
#define LWIP_NETIF_STATUS_CALLBACK      1
#define LWIP_RAW                        1
#define LWIP_UDP                        1
#define LWIP_TCP                        1
#define SO_REUSE                        1
#define LWIP_DHCP                       1
#define LWIP_DNS                        1
#define LWIP_NETIF_HOSTNAME             0
#define LWIP_STATS                      0
#define MEM_OVERFLOW_CHECK              0
#define MEM_ALIGNMENT                   8
#define MEM_SIZE                        (64 * 1024)
#define MEMP_NUM_PBUF                   32
#define MEMP_NUM_NETCONN                32
#define MEMP_NUM_TCP_PCB                16
#define MEMP_NUM_UDP_PCB                16
#define PBUF_POOL_SIZE                  32
#define TCP_MSS                         1460
#define TCP_WND                         (4 * TCP_MSS)
#define TCP_SND_BUF                     (4 * TCP_MSS)

#endif
