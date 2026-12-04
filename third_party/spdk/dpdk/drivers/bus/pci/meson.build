# SPDX-License-Identifier: BSD-3-Clause
# Copyright(c) 2017 Intel Corporation

deps += ['pci']
headers = files('rte_bus_pci.h')
if is_os
    headers += files('os/rte_bus_pci_os.h')
endif
driver_sdk_headers = files('bus_pci_driver.h')
sources = files('pci_common.c',
    'pci_params.c')
if is_os
    sources += files('os/pci.c')
    includes += include_directories(
            'os',
            '../../../lib/eal/os',
    )
elif is_linux
    sources += files(
            'pci_common_uio.c',
            'linux/pci.c',
            'linux/pci_uio.c',
            'linux/pci_vfio.c',
    )
    includes += include_directories('linux')
elif is_freebsd
    sources += files(
            'pci_common_uio.c',
            'bsd/pci.c',
    )
    includes += include_directories('bsd')
elif is_windows
    sources += files(
            'windows/pci.c',
            'windows/pci_netuio.c',
    )
    includes += include_directories('windows')
endif

require_iova_in_mbuf = false

deps += ['kvargs']
