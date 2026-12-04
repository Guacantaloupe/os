#ifndef KERNEL_NET_LWIP_PORT_H
#define KERNEL_NET_LWIP_PORT_H

/* Start lwIP's scheduler-backed tcpip thread and built-in loopback netif. */
int lwip_service_start(void);

#endif
