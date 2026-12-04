Upstream: https://github.com/lwip-tcpip/lwip
Upstream commit: 3aa95579e578b97b42d7871fe480f2601313066e
Upstream tree date: 2026-11-24
License: BSD-3-Clause (see `COPYING`)

The freestanding kernel build compiles the lwIP core, IPv4, and Ethernet
interface sources into `lwip.a` for x86-64 and AArch64. The local port uses
`NO_SYS=1`, so only the callback/raw API is enabled; socket and netconn APIs
are disabled. `sys_now()` maps the kernel's 100 Hz tick to milliseconds.

This is build integration only. No NIC driver, packet ingress/egress path,
network service, timer polling loop, or runtime network validation is present.
The upstream BUILDING guide states that OS/platform ports are normally
provided by the user; it also documents the reduced API available in NO_SYS
mode.
