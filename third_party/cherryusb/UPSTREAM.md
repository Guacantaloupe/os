Upstream: https://github.com/cherry-embedded/CherryUSB
Upstream commit: fd76ba101d829fff80272a2038c5caa89de9b42d
Upstream version: 1.6.1
License: Apache-2.0 (see `LICENSE`)

The source is vendored for evaluation. It is not part of either kernel build
yet. CherryUSB's host core requires an OSAL (threads, mutexes, semaphores,
timers, allocation and critical sections) and a hardware-controller port that
implements its HCD callbacks. This kernel has neither a USB HCD nor a CherryUSB
OSAL, so there is no USB enumeration or class-driver runtime path.

The porting boundary is documented in `docs/zh/quick_start/transplant.rst`,
`docs/zh/api/api_host.rst`, and `docs/zh/api/api_port.rst` in the upstream
tree. The eventual host stack and class drivers should run behind an isolated
driver/service boundary, with controller DMA and IRQ authority granted by
kernel policy.
