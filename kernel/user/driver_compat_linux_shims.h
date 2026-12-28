#ifndef OS_USER_DRIVER_COMPAT_LINUX_SHIMS_H
#define OS_USER_DRIVER_COMPAT_LINUX_SHIMS_H

#include <stdint.h>
#include "driver_compat_code_cache.h"
#include "driver_compat_elf64_loader.h"
#include "driver_compat_linux_link_set.h"
#include "driver_compat_linux_netdev_bridge.h"

#define DRIVER_COMPAT_LINUX_SHIM_REGISTRY_ABI_VERSION 76U
#define DRIVER_COMPAT_LINUX_SHIM_EXPORT_MAX 256U
#define DRIVER_COMPAT_LINUX_MUTEX_MAX 64U
#define DRIVER_COMPAT_LINUX_SPINLOCK_MAX 64U
#define DRIVER_COMPAT_LINUX_RWLOCK_MAX 64U
#define DRIVER_COMPAT_LINUX_WORKQUEUE_MAX 16U
#define DRIVER_COMPAT_LINUX_WORK_ITEM_MAX 128U
#define DRIVER_COMPAT_LINUX_TIMER_MAX 128U
#define DRIVER_COMPAT_LINUX_SYSTEM_PERCPU_WQ_HANDLE \
    UINT64_C(0xFFFFF00000000001)
#define DRIVER_COMPAT_LINUX_SHIM_NAME_MAX \
    DRIVER_COMPAT_ELF64_SYMBOL_NAME_MAX
#define DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_MAX (1U << 16)
#define DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_GPL_ONLY 0x1U
#define DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_FLAGS_MASK \
    DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_GPL_ONLY
#define DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU UINT32_MAX

typedef enum {
    DRIVER_COMPAT_LINUX_SHIM_MEMCPY = 0x4C580001U,
    DRIVER_COMPAT_LINUX_SHIM_MEMMOVE = 0x4C580002U,
    DRIVER_COMPAT_LINUX_SHIM_MEMSET = 0x4C580003U,
    DRIVER_COMPAT_LINUX_SHIM_MEMCMP = 0x4C580004U,
    DRIVER_COMPAT_LINUX_SHIM_KMALLOC = 0x4C580005U,
    DRIVER_COMPAT_LINUX_SHIM_KFREE = 0x4C580006U,
    DRIVER_COMPAT_LINUX_SHIM_KMALLOC_ARRAY = 0x4C580007U,
    DRIVER_COMPAT_LINUX_SHIM_KFREE_SENSITIVE = 0x4C580008U,
    DRIVER_COMPAT_LINUX_SHIM_STRLEN = 0x4C580009U,
    DRIVER_COMPAT_LINUX_SHIM_STRNLEN = 0x4C58000AU,
    DRIVER_COMPAT_LINUX_SHIM_MEMCHR = 0x4C58000BU,
    DRIVER_COMPAT_LINUX_SHIM_MEMCHR_INV = 0x4C58000CU,
    DRIVER_COMPAT_LINUX_SHIM_KMEMDUP = 0x4C58000DU,
    DRIVER_COMPAT_LINUX_SHIM_KSTRDUP = 0x4C58000EU,
    DRIVER_COMPAT_LINUX_SHIM_KSTRNDUP = 0x4C58000FU,
    DRIVER_COMPAT_LINUX_SHIM_STRCMP = 0x4C580010U,
    DRIVER_COMPAT_LINUX_SHIM_STRNCMP = 0x4C580011U,
    DRIVER_COMPAT_LINUX_SHIM_STRCHR = 0x4C580012U,
    DRIVER_COMPAT_LINUX_SHIM_STRRCHR = 0x4C580013U,
    DRIVER_COMPAT_LINUX_SHIM_PRINTK = 0x4C580014U,
    DRIVER_COMPAT_LINUX_SHIM_STRSCPY = 0x4C580015U,
    DRIVER_COMPAT_LINUX_SHIM_REQUEST_IRQ = 0x4C580016U,
    DRIVER_COMPAT_LINUX_SHIM_REQUEST_THREADED_IRQ = 0x4C580017U,
    DRIVER_COMPAT_LINUX_SHIM_FREE_IRQ = 0x4C580018U,
    DRIVER_COMPAT_LINUX_SHIM_IOREMAP = 0x4C580019U,
    DRIVER_COMPAT_LINUX_SHIM_IOUNMAP = 0x4C58001AU,
    DRIVER_COMPAT_LINUX_SHIM_MUTEX_INIT = 0x4C58001BU,
    DRIVER_COMPAT_LINUX_SHIM_MUTEX_INIT_GENERIC = 0x4C58001CU,
    DRIVER_COMPAT_LINUX_SHIM_MUTEX_LOCK = 0x4C58001DU,
    DRIVER_COMPAT_LINUX_SHIM_MUTEX_LOCK_INTERRUPTIBLE = 0x4C58001EU,
    DRIVER_COMPAT_LINUX_SHIM_MUTEX_LOCK_KILLABLE = 0x4C58001FU,
    DRIVER_COMPAT_LINUX_SHIM_MUTEX_TRYLOCK = 0x4C580020U,
    DRIVER_COMPAT_LINUX_SHIM_MUTEX_UNLOCK = 0x4C580021U,
    DRIVER_COMPAT_LINUX_SHIM_MUTEX_IS_LOCKED = 0x4C580022U,
    DRIVER_COMPAT_LINUX_SHIM_MUTEX_DESTROY = 0x4C580023U,
    DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN = 0x4C580024U,
    DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN_INTERRUPTIBLE = 0x4C580025U,
    DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN_KILLABLE = 0x4C580026U,
    DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN_TRYLOCK = 0x4C580027U,
    DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN_TIMEOUT = 0x4C580028U,
    DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_UP = 0x4C580029U,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK = 0x4C58002AU,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_NESTED = 0x4C58002BU,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_NEST_LOCK = 0x4C58002CU,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_IRQSAVE = 0x4C58002DU,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_IRQSAVE_NESTED = 0x4C58002EU,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_IRQ = 0x4C58002FU,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_BH = 0x4C580030U,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_TRYLOCK = 0x4C580031U,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_TRYLOCK_BH = 0x4C580032U,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_TRYLOCK_IRQ = 0x4C580033U,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_TRYLOCK_IRQSAVE = 0x4C580034U,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK = 0x4C580035U,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK_IRQRESTORE = 0x4C580036U,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK_IRQ = 0x4C580037U,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK_BH = 0x4C580038U,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_IS_LOCKED = 0x4C580039U,
    DRIVER_COMPAT_LINUX_SHIM_READ_LOCK = 0x4C58003BU,
    DRIVER_COMPAT_LINUX_SHIM_READ_TRYLOCK = 0x4C58003CU,
    DRIVER_COMPAT_LINUX_SHIM_READ_UNLOCK = 0x4C58003DU,
    DRIVER_COMPAT_LINUX_SHIM_READ_LOCK_BH = 0x4C58003EU,
    DRIVER_COMPAT_LINUX_SHIM_READ_UNLOCK_BH = 0x4C58003FU,
    DRIVER_COMPAT_LINUX_SHIM_WRITE_LOCK = 0x4C580040U,
    DRIVER_COMPAT_LINUX_SHIM_WRITE_TRYLOCK = 0x4C580041U,
    DRIVER_COMPAT_LINUX_SHIM_WRITE_UNLOCK = 0x4C580042U,
    DRIVER_COMPAT_LINUX_SHIM_WRITE_LOCK_BH = 0x4C580043U,
    DRIVER_COMPAT_LINUX_SHIM_WRITE_UNLOCK_BH = 0x4C580044U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_ALLOC_COHERENT = 0x4C580045U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_FREE_COHERENT = 0x4C580046U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_ALLOC_ATTRS = 0x4C580047U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_FREE_ATTRS = 0x4C580048U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_MAPPING_ERROR = 0x4C580049U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_SET_MASK = 0x4C58004AU,
    DRIVER_COMPAT_LINUX_SHIM_DMA_SET_COHERENT_MASK = 0x4C58004BU,
    DRIVER_COMPAT_LINUX_SHIM_DMA_SET_MASK_AND_COHERENT = 0x4C58004CU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_SET_MASTER = 0x4C58004DU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_CLEAR_MASTER = 0x4C58004EU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_IOMAP = 0x4C58004FU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_IOMAP_RANGE = 0x4C580050U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_IOUNMAP = 0x4C580051U,
    DRIVER_COMPAT_LINUX_SHIM_PCIM_IOMAP = 0x4C580052U,
    DRIVER_COMPAT_LINUX_SHIM_PCIM_IOMAP_RANGE = 0x4C580053U,
    DRIVER_COMPAT_LINUX_SHIM_PCIM_IOUNMAP = 0x4C580054U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_ENABLE_DEVICE = 0x4C580055U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_ENABLE_DEVICE_MEM = 0x4C580056U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_DISABLE_DEVICE = 0x4C580057U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_READ_CONFIG_BYTE = 0x4C580058U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_READ_CONFIG_WORD = 0x4C580059U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_READ_CONFIG_DWORD = 0x4C58005AU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_REQUEST_REGION = 0x4C58005BU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_REQUEST_REGIONS = 0x4C58005CU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_REQUEST_SELECTED_REGIONS = 0x4C58005DU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_REQUEST_REGIONS_EXCLUSIVE = 0x4C58005EU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_REQUEST_SELECTED_REGIONS_EXCLUSIVE =
        0x4C58005FU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_RELEASE_REGION = 0x4C580060U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_RELEASE_REGIONS = 0x4C580061U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_RELEASE_SELECTED_REGIONS = 0x4C580062U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_MAP_SINGLE_ATTRS = 0x4C580063U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_UNMAP_SINGLE_ATTRS = 0x4C580064U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_MAP_SINGLE = 0x4C580065U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_UNMAP_SINGLE = 0x4C580066U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_SYNC_SINGLE_FOR_CPU = 0x4C580067U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_SYNC_SINGLE_FOR_DEVICE = 0x4C580068U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_MAP_PAGE_ATTRS = 0x4C580069U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_UNMAP_PAGE_ATTRS = 0x4C58006AU,
    DRIVER_COMPAT_LINUX_SHIM_DMA_MAP_SG_ATTRS = 0x4C58006BU,
    DRIVER_COMPAT_LINUX_SHIM_DMA_UNMAP_SG_ATTRS = 0x4C58006CU,
    DRIVER_COMPAT_LINUX_SHIM_DMA_SYNC_SG_FOR_CPU = 0x4C58006DU,
    DRIVER_COMPAT_LINUX_SHIM_DMA_SYNC_SG_FOR_DEVICE = 0x4C58006EU,
    DRIVER_COMPAT_LINUX_SHIM_SG_INIT_TABLE = 0x4C58006FU,
    DRIVER_COMPAT_LINUX_SHIM_SG_INIT_ONE = 0x4C580070U,
    DRIVER_COMPAT_LINUX_SHIM_SG_ALLOC_TABLE = 0x4C580071U,
    DRIVER_COMPAT_LINUX_SHIM_SG_FREE_TABLE = 0x4C580072U,
    DRIVER_COMPAT_LINUX_SHIM_SG_NEXT = 0x4C580073U,
    DRIVER_COMPAT_LINUX_SHIM_SG_NENTS = 0x4C580074U,
    DRIVER_COMPAT_LINUX_SHIM_SG_NENTS_FOR_LEN = 0x4C580075U,
    DRIVER_COMPAT_LINUX_SHIM_SG_LAST = 0x4C580076U,
    DRIVER_COMPAT_LINUX_SHIM_GET_FREE_PAGES = 0x4C580077U,
    DRIVER_COMPAT_LINUX_SHIM_GET_ZEROED_PAGE = 0x4C580078U,
    DRIVER_COMPAT_LINUX_SHIM_FREE_PAGES = 0x4C580079U,
    DRIVER_COMPAT_LINUX_SHIM_FREE_PAGE = 0x4C58007AU,
    DRIVER_COMPAT_LINUX_SHIM_ALLOC_PAGES = 0x4C58007BU,
    DRIVER_COMPAT_LINUX_SHIM_FREE_PAGES_STRUCT = 0x4C58007CU,
    DRIVER_COMPAT_LINUX_SHIM_REQUEST_FIRMWARE = 0x4C58007DU,
    DRIVER_COMPAT_LINUX_SHIM_RELEASE_FIRMWARE = 0x4C58007EU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_REGISTER_DRIVER = 0x4C58007FU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_UNREGISTER_DRIVER = 0x4C580080U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_ALLOC_IRQ_VECTORS = 0x4C580081U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_IRQ_VECTOR = 0x4C580082U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_FREE_IRQ_VECTORS = 0x4C580083U,
    DRIVER_COMPAT_LINUX_SHIM_ALLOC_WORKQUEUE_KEY = 0x4C580084U,
    DRIVER_COMPAT_LINUX_SHIM_DESTROY_WORKQUEUE = 0x4C580085U,
    DRIVER_COMPAT_LINUX_SHIM_QUEUE_WORK_ON = 0x4C580086U,
    DRIVER_COMPAT_LINUX_SHIM_CANCEL_WORK_SYNC = 0x4C580087U,
    DRIVER_COMPAT_LINUX_SHIM_WORK_BUSY = 0x4C580088U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_SET_MAX_SEG_SIZE = 0x4C580089U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_ENABLE_MSI = 0x4C58008AU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_DISABLE_MSI = 0x4C58008BU,
    DRIVER_COMPAT_LINUX_SHIM_FLUSH_WORKQUEUE = 0x4C58008CU,
    DRIVER_COMPAT_LINUX_SHIM_DEVM_KMALLOC = 0x4C58008DU,
    DRIVER_COMPAT_LINUX_SHIM_DEVM_KMALLOC_ARRAY = 0x4C58008EU,
    DRIVER_COMPAT_LINUX_SHIM_DEVM_KFREE = 0x4C58008FU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_SELECT_BARS = 0x4C580090U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_IOREMAP_BAR = 0x4C580091U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_SET_MWI = 0x4C580092U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_CLEAR_MWI = 0x4C580093U,
    DRIVER_COMPAT_LINUX_SHIM_PCIX_GET_MMRBC = 0x4C580094U,
    DRIVER_COMPAT_LINUX_SHIM_PCIX_SET_MMRBC = 0x4C580095U,
    DRIVER_COMPAT_LINUX_SHIM_CSUM_IPV6_MAGIC = 0x4C580096U,
    DRIVER_COMPAT_LINUX_SHIM_FIND_NEXT_BIT = 0x4C580097U,
    DRIVER_COMPAT_LINUX_SHIM_COMPILER_FAIL_STOP = 0x4C580098U,
    DRIVER_COMPAT_LINUX_SHIM_MSLEEP = 0x4C580099U,
    DRIVER_COMPAT_LINUX_SHIM_MSLEEP_INTERRUPTIBLE = 0x4C58009AU,
    DRIVER_COMPAT_LINUX_SHIM_USLEEP_RANGE_STATE = 0x4C58009BU,
    DRIVER_COMPAT_LINUX_SHIM_UDELAY = 0x4C58009CU,
    DRIVER_COMPAT_LINUX_SHIM_CONST_UDELAY = 0x4C58009DU,
    DRIVER_COMPAT_LINUX_SHIM_ETHTOOL_LEGACY_U32_TO_LINK_MODE =
        0x4C58009EU,
    DRIVER_COMPAT_LINUX_SHIM_ETHTOOL_LINK_MODE_TO_LEGACY_U32 =
        0x4C58009FU,
    DRIVER_COMPAT_LINUX_SHIM_NETDEV_DIAGNOSTIC = 0x4C5800A0U,
    DRIVER_COMPAT_LINUX_SHIM_INIT_TIMER_KEY = 0x4C5800A1U,
    DRIVER_COMPAT_LINUX_SHIM_DELAYED_WORK_TIMER_FN = 0x4C5800A2U,
    DRIVER_COMPAT_LINUX_SHIM_QUEUE_DELAYED_WORK_ON = 0x4C5800A3U,
    DRIVER_COMPAT_LINUX_SHIM_CANCEL_DELAYED_WORK_SYNC = 0x4C5800A4U,
    DRIVER_COMPAT_LINUX_SHIM_MOD_DELAYED_WORK_ON = 0x4C5800A5U,
    DRIVER_COMPAT_LINUX_SHIM_ALLOC_SKB = 0x4C5800A6U,
    DRIVER_COMPAT_LINUX_SHIM_NAPI_ALLOC_SKB = 0x4C5800A7U,
    DRIVER_COMPAT_LINUX_SHIM_NAPI_CONSUME_SKB = 0x4C5800A8U,
    DRIVER_COMPAT_LINUX_SHIM_CONSUME_SKB = 0x4C5800A9U,
    DRIVER_COMPAT_LINUX_SHIM_DQL_RESET = 0x4C5800AAU,
    DRIVER_COMPAT_LINUX_SHIM_PRINT_HEX_DUMP = 0x4C5800ABU,
    DRIVER_COMPAT_LINUX_SHIM_PSKB_EXPAND_HEAD = 0x4C5800ACU,
    DRIVER_COMPAT_LINUX_SHIM_DQL_COMPLETED = 0x4C5800ADU,
    DRIVER_COMPAT_LINUX_SHIM_NETIF_SCHEDULE_QUEUE = 0x4C5800AEU,
    DRIVER_COMPAT_LINUX_SHIM_NETIF_TX_WAKE_QUEUE = 0x4C5800AFU,
    DRIVER_COMPAT_LINUX_SHIM_NAPI_COMPLETE_DONE = 0x4C5800B0U,
    DRIVER_COMPAT_LINUX_SHIM_SKB_PUT = 0x4C5800B1U,
    DRIVER_COMPAT_LINUX_SHIM_UNREGISTER_NETDEV = 0x4C5800B2U,
    DRIVER_COMPAT_LINUX_SHIM_FREE_NETDEV = 0x4C5800B3U,
    DRIVER_COMPAT_LINUX_SHIM_SKB_TRIM = 0x4C5800B4U,
    DRIVER_COMPAT_LINUX_SHIM_ETH_TYPE_TRANS = 0x4C5800B5U,
    DRIVER_COMPAT_LINUX_SHIM_NAPI_GRO_RECEIVE = 0x4C5800B6U,
    DRIVER_COMPAT_LINUX_SHIM_NAPI_BUILD_SKB = 0x4C5800B7U,
    DRIVER_COMPAT_LINUX_SHIM_NETDEV_ALLOC_FRAG_ALIGN = 0x4C5800B8U,
    DRIVER_COMPAT_LINUX_SHIM_PAGE_FRAG_FREE = 0x4C5800B9U,
    DRIVER_COMPAT_LINUX_SHIM_DYNAMIC_NETDEV_DBG = 0x4C5800BAU,
    DRIVER_COMPAT_LINUX_SHIM_IS_VMALLOC_ADDR = 0x4C5800BBU,
    DRIVER_COMPAT_LINUX_SHIM_DEV_ERR = 0x4C5800BCU,
    DRIVER_COMPAT_LINUX_SHIM_DEV_DRIVER_STRING = 0x4C5800BDU,
    DRIVER_COMPAT_LINUX_SHIM_WARN_PRINTK = 0x4C5800BEU,
    DRIVER_COMPAT_LINUX_SHIM_SKB_CLONE_TX_TIMESTAMP = 0x4C5800BFU,
    DRIVER_COMPAT_LINUX_SHIM_SKB_PAD = 0x4C5800C0U,
    DRIVER_COMPAT_LINUX_SHIM_SKB_COPY_BITS = 0x4C5800C1U,
    DRIVER_COMPAT_LINUX_SHIM_PSKB_PULL_TAIL = 0x4C5800C2U,
    DRIVER_COMPAT_LINUX_SHIM_SKB_TSTAMP_TX = 0x4C5800C3U,
    DRIVER_COMPAT_LINUX_SHIM_NET_RATELIMIT = 0x4C5800C4U,
    DRIVER_COMPAT_LINUX_SHIM_NAPI_GET_FRAGS = 0x4C5800C5U,
    DRIVER_COMPAT_LINUX_SHIM_REGISTER_NETDEV = 0x4C5800C6U,
    DRIVER_COMPAT_LINUX_SHIM_NAPI_GRO_FRAGS = 0x4C5800C7U,
    DRIVER_COMPAT_LINUX_SHIM_DEV_ADDR_MOD = 0x4C5800D2U,
    DRIVER_COMPAT_LINUX_SHIM_SYNCHRONIZE_IRQ = 0x4C5800D3U,
    DRIVER_COMPAT_LINUX_SHIM_VZALLOC = 0x4C5800D4U,
    DRIVER_COMPAT_LINUX_SHIM_VFREE = 0x4C5800D5U,
    DRIVER_COMPAT_LINUX_SHIM_NAPI_ENABLE = 0x4C5800D6U,
    DRIVER_COMPAT_LINUX_SHIM_NAPI_DISABLE = 0x4C5800D7U,
    DRIVER_COMPAT_LINUX_SHIM_NETIF_DEVICE_ATTACH = 0x4C5800D8U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_ENABLE_WAKE = 0x4C5800D9U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_SAVE_STATE = 0x4C5800DAU,
    DRIVER_COMPAT_LINUX_SHIM_DEVICE_SET_WAKEUP_ENABLE = 0x4C5800DBU,
    DRIVER_COMPAT_LINUX_SHIM_NETIF_CARRIER_OFF = 0x4C5800DCU,
    DRIVER_COMPAT_LINUX_SHIM_LOCAL_BH_ENABLE_IP = 0x4C5800DDU,
    DRIVER_COMPAT_LINUX_SHIM_NETIF_DEVICE_DETACH = 0x4C5800DEU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_WAKE_FROM_D3 = 0x4C5800DFU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_SET_POWER_STATE = 0x4C5800E0U,
    DRIVER_COMPAT_LINUX_SHIM_NETIF_CARRIER_ON = 0x4C5800E1U,
    DRIVER_COMPAT_LINUX_SHIM_COND_RESCHED_STATIC_CALL = 0x4C5800E2U,
    DRIVER_COMPAT_LINUX_SHIM_IOWRITE16_REP_DENIED = 0x4C5800E3U,
    DRIVER_COMPAT_LINUX_SHIM_IOREAD16_REP_DENIED = 0x4C5800E4U,
    DRIVER_COMPAT_LINUX_SHIM_ETH_VALIDATE_ADDR = 0x4C5800E5U,
    DRIVER_COMPAT_LINUX_SHIM_ETHTOOL_GET_TS_INFO = 0x4C5800E6U,
    DRIVER_COMPAT_LINUX_SHIM_PSKB_TRIM = 0x4C5800C8U,
    DRIVER_COMPAT_LINUX_SHIM_ALLOC_ETHERDEV_MQS = 0x4C5800C9U,
    DRIVER_COMPAT_LINUX_SHIM_NETIF_NAPI_ADD_WEIGHT = 0x4C5800CAU,
    DRIVER_COMPAT_LINUX_SHIM_NAPI_SCHEDULE_PREP = 0x4C5800CBU,
    DRIVER_COMPAT_LINUX_SHIM___NAPI_SCHEDULE = 0x4C5800CCU,
    DRIVER_COMPAT_LINUX_SHIM_DISABLE_HARDIRQ = 0x4C5800CDU,
    DRIVER_COMPAT_LINUX_SHIM_ENABLE_IRQ = 0x4C5800CEU,
    DRIVER_COMPAT_LINUX_SHIM_PUT_DEVMAP_PAGE_REFS = 0x4C5800CFU,
    DRIVER_COMPAT_LINUX_SHIM_FOLIO_PUT = 0x4C5800D0U,
    DRIVER_COMPAT_LINUX_SHIM_KMALLOC_TRACE = 0x4C5800D1U,
    DRIVER_COMPAT_LINUX_SHIM_TEXTSEARCH_REGISTER = 0x4C5800E7U,
    DRIVER_COMPAT_LINUX_SHIM_TEXTSEARCH_UNREGISTER = 0x4C5800E8U,
    DRIVER_COMPAT_LINUX_SHIM_NLS_REGISTER = 0x4C5800E9U,
    DRIVER_COMPAT_LINUX_SHIM_NLS_UNREGISTER = 0x4C5800EAU,
    DRIVER_COMPAT_LINUX_SHIM_CRYPTO_REGISTER_SHASH = 0x4C5800EBU,
    DRIVER_COMPAT_LINUX_SHIM_CRYPTO_UNREGISTER_SHASH = 0x4C5800ECU,
    DRIVER_COMPAT_LINUX_SHIM_CRYPTO_REGISTER_SHASHES = 0x4C5800EDU,
    DRIVER_COMPAT_LINUX_SHIM_CRYPTO_UNREGISTER_SHASHES = 0x4C5800EEU,
    DRIVER_COMPAT_LINUX_SHIM_CRYPTO_REGISTER_ALG = 0x4C5800EFU,
    DRIVER_COMPAT_LINUX_SHIM_CRYPTO_UNREGISTER_ALG = 0x4C5800F0U,
    DRIVER_COMPAT_LINUX_SHIM_CRC32_LE = 0x4C5800F1U,
    DRIVER_COMPAT_LINUX_SHIM_CRYPTO_XOR = 0x4C5800F2U,
    DRIVER_COMPAT_LINUX_SHIM_CHACHA_BLOCK_GENERIC = 0x4C5800F3U,
    DRIVER_COMPAT_LINUX_SHIM_HCHACHA_BLOCK_GENERIC = 0x4C5800F4U,
    DRIVER_COMPAT_LINUX_SHIM_NS_TO_TIMESPEC64 = 0x4C5800F5U,
    DRIVER_COMPAT_LINUX_SHIM_ETHTOOL_OP_GET_LINK = 0x4C5800F6U,
    DRIVER_COMPAT_LINUX_SHIM_PCIE_CAPABILITY_READ_WORD = 0x4C5800F7U,
    DRIVER_COMPAT_LINUX_SHIM_PCIE_CAPABILITY_READ_DWORD = 0x4C5800F8U,
    DRIVER_COMPAT_LINUX_SHIM_KTIME_GET_REAL_TS64 = 0x4C5800F9U,
    DRIVER_COMPAT_LINUX_SHIM_KTIME_GET_WITH_OFFSET = 0x4C5800FAU,
    DRIVER_COMPAT_LINUX_SHIM_NETDEV_ALLOC_SKB = 0x4C5800FBU,
    DRIVER_COMPAT_LINUX_SHIM_MOD_TIMER = 0x4C5800FCU,
    DRIVER_COMPAT_LINUX_SHIM_TIMER_DELETE_SYNC = 0x4C5800FDU,
    DRIVER_COMPAT_LINUX_SHIM_NETDEV_RSS_KEY_FILL = 0x4C5800FEU,
    DRIVER_COMPAT_LINUX_SHIM_TIMECOUNTER_INIT = 0x4C5800FFU,
    DRIVER_COMPAT_LINUX_SHIM_TIMECOUNTER_READ = 0x4C580100U,
    DRIVER_COMPAT_LINUX_SHIM_TIMECOUNTER_CYC2TIME = 0x4C580101U,
    DRIVER_COMPAT_LINUX_SHIM_VMALLOC = 0x4C580102U,
    DRIVER_COMPAT_LINUX_SHIM_TEXTSEARCH_PREPARE = 0x4C580103U,
    DRIVER_COMPAT_LINUX_SHIM_TEXTSEARCH_DESTROY = 0x4C580104U,
    DRIVER_COMPAT_LINUX_SHIM_TEXTSEARCH_FIND_CONTINUOUS = 0x4C580105U,
    /* Internal thunk, never resolved as an ELF import. */
    DRIVER_COMPAT_LINUX_SHIM_TEXTSEARCH_LINEAR_DATA = 0x4C580106U,
} driver_compat_linux_builtin_shim_id_t;

#define DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION 64U
#define DRIVER_COMPAT_LINUX_RSS_KEY_SIZE 52U
#define DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE 4096ULL
#define DRIVER_COMPAT_LINUX_MMIO_HOST_BASE 0x500000000ULL
#define DRIVER_COMPAT_LINUX_MMIO_GUEST_BASE 0xFFFF800000000000ULL
#define DRIVER_COMPAT_LINUX_GUEST_DIRECT_MAP_BASE 0xFFFF888000000000ULL
#define DRIVER_COMPAT_LINUX_SYNTHETIC_PHYS_BASE UINT64_C(0x100000000)
#define DRIVER_COMPAT_LINUX_MMIO_GRANT_MAX 6U
#define DRIVER_COMPAT_LINUX_MMIO_MAPPING_MAX 8U
#define DRIVER_COMPAT_LINUX_MMIO_SLOT_STRIDE \
    (4096ULL * DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE)
#define DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX 128U
#define DRIVER_COMPAT_LINUX_DMA_MAX_PAGES 512U
#define DRIVER_COMPAT_LINUX_DMA_HOST_BASE 0x600000000ULL
#define DRIVER_COMPAT_LINUX_DMA_GUEST_BASE 0xFFFF700000000000ULL
#define DRIVER_COMPAT_LINUX_DMA_SLOT_STRIDE \
    ((uint64_t)DRIVER_COMPAT_LINUX_DMA_MAX_PAGES * \
     DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE)
#define DRIVER_COMPAT_LINUX_SG_TABLE_ALLOCATION_MAX 128U
#define DRIVER_COMPAT_LINUX_PAGE_ALLOCATION_MAX 128U
#define DRIVER_COMPAT_LINUX_PAGE_FRAG_MAX 64U
#define DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX 128U
#define DRIVER_COMPAT_LINUX_QDISC_SCHEDULE_MAX 64U
#define DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_UNAVAILABLE 0U
#define DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_ALLOCATED 1U
#define DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED 2U
#define DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_UNREGISTERING 3U
#define DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_MAX 4U
#define DRIVER_COMPAT_LINUX_VMALLOC_ALLOCATION_MAX 32U
#define DRIVER_COMPAT_LINUX_VMALLOC_MAX_BYTES (1024U * 1024U)

typedef struct {
    uint64_t netdev_address;
    uint32_t state;
    uint32_t active;
    uint32_t reserved;
    uint32_t reserved2;
    uint64_t allocation_address;
    uint64_t tx_queue_address;
    uint64_t rx_queue_address;
    uint64_t qdisc_address;
    uint64_t dev_addr_address;
    uint64_t napi_address;
    uint64_t napi_poll_address;
    uint32_t allocation_size;
    uint32_t private_size;
    uint32_t tx_queue_count;
    uint32_t rx_queue_count;
    uint32_t napi_weight;
    uint32_t owner_reserved;
    /* 0=idle, 1=queued for poll, 2=poll callback executing. */
    uint32_t napi_queue_state;
    uint32_t napi_queue_reserved;
} driver_compat_linux_netdev_lifecycle_t;
typedef struct {
    uint64_t guest_address;
    uint64_t requested_size;
    uint64_t mapped_size;
    uint64_t netdev_address;
    uint32_t active;
    uint32_t reserved;
} driver_compat_linux_vmalloc_allocation_t;
#define DRIVER_COMPAT_LINUX_FIRMWARE_MAP_MAX 16U
#define DRIVER_COMPAT_LINUX_FIRMWARE_REQUEST_MAX 16U
#define DRIVER_COMPAT_LINUX_DEVM_ALLOCATION_MAX 128U
#define DRIVER_COMPAT_LINUX_FIRMWARE_NAME_MAX 127U
#define DRIVER_COMPAT_LINUX_FIRMWARE_HOST_BASE 0x700000000ULL
#define DRIVER_COMPAT_LINUX_FIRMWARE_SLOT_STRIDE (16ULL * 1024ULL * 1024ULL)
#define DRIVER_COMPAT_LINUX_IRQ_VECTOR_MAX 8U
#define DRIVER_COMPAT_LINUX_IRQ_NUMBER_BASE 0x70000000U
#define DRIVER_COMPAT_LINUX_PCI_IRQ_MODE_NONE 0U
#define DRIVER_COMPAT_LINUX_PCI_IRQ_MODE_MSI 1U
#define DRIVER_COMPAT_LINUX_PCI_IRQ_MODE_MSIX 2U
#define DRIVER_COMPAT_LINUX_PCI_IRQ_MODE_INTX 3U

typedef struct {
    uint32_t irq_cap_handle;
    uint32_t linux_irq_number;
    int32_t endpoint_cap_handle;
    uint32_t handler_offset;
    uint32_t thread_handler_offset;
    uint32_t allocated;
    uint32_t registered;
    uint32_t callback_active;
    uint32_t reserved;
    uint64_t dev_id;
} driver_compat_linux_irq_vector_t;
typedef struct {
    uint64_t guest_address;
    uint32_t locked;
    uint32_t reserved;
} driver_compat_linux_mutex_state_t;

typedef struct {
    uint64_t guest_address;
    uint64_t irq_flags;
    uint32_t locked;
    uint32_t irq_mode;
} driver_compat_linux_spinlock_state_t;

typedef struct {
    uint64_t guest_table_address;
    uint64_t guest_sglist_address;
    uint32_t entries;
    uint32_t active;
} driver_compat_linux_sg_table_allocation_t;

typedef struct {
    uint64_t guest_address;
    /* Synthetic vmemmap address backed by this driver's private guest heap. */
    uint64_t guest_page_handle;
    uint64_t size;
    uint64_t dma_iova;
    uint32_t dma_offset;
    uint32_t dma_size;
    uint32_t dma_direction;
    uint32_t dma_state;
    uint32_t skb_frag_refs;
    uint32_t order;
    uint32_t active;
} driver_compat_linux_page_allocation_t;

#define DRIVER_COMPAT_LINUX_PAGE_FRAG_FREE 0U
#define DRIVER_COMPAT_LINUX_PAGE_FRAG_ALLOCATED 1U
#define DRIVER_COMPAT_LINUX_PAGE_FRAG_DMA_DEVICE 2U
#define DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_PENDING_DMA 3U
#define DRIVER_COMPAT_LINUX_PAGE_FRAG_CPU_OWNED 4U
#define DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_CPU_OWNED 5U
#define DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_RELEASED 6U
#define DRIVER_COMPAT_LINUX_SKB_OWNER_PRIVATE 0U
#define DRIVER_COMPAT_LINUX_SKB_OWNER_PAGE_FRAG 1U

typedef struct {
    uint64_t base_address;
    uint64_t page_handle;
    uint64_t dma_address;
    uint32_t fragment_size;
    uint32_t dma_offset;
    uint32_t dma_size;
    uint32_t dma_attrs;
    uint32_t dma_direction;
    uint32_t reference_count;
    uint32_t state;
    uint32_t page_allocation_slot;
    uint32_t skb_allocation_slot;
    uint32_t active;
    uint32_t reserved;
} driver_compat_linux_page_frag_t;


typedef struct {
    const char *name;
    uint32_t name_length;
    uint32_t cap_handle;
    uint64_t size;
    uint64_t mapping_base;
    uint32_t mapped;
    uint32_t reserved;
} driver_compat_linux_firmware_map_t;

typedef struct {
    uint64_t firmware_struct;
    uint64_t firmware_data;
    uint32_t map_index;
    uint32_t active;
} driver_compat_linux_firmware_request_t;

typedef struct {
    uint64_t device_address;
    uint64_t guest_address;
    uint64_t size;
    uint32_t active;
    uint32_t reserved;
} driver_compat_linux_devm_allocation_t;

typedef struct {
    uint64_t skb_address;
    uint64_t head_address;
    uint64_t dev_address;
    uint32_t head_allocation_size;
    uint32_t headroom;
    uint32_t active;
    uint32_t owner_kind;
    uint32_t page_frag_slot;
    uint32_t reserved;
} driver_compat_linux_skb_allocation_t;

typedef struct {
    uint32_t skb_size;
    uint32_t skb_next_offset;
    uint32_t skb_dev_offset;
    uint32_t skb_sk_offset;
    uint32_t skb_protocol_offset;
    uint32_t skb_mac_header_offset;
    uint32_t skb_pkt_type_offset;
    uint32_t skb_len_offset;
    uint32_t skb_data_len_offset;
    uint32_t skb_truesize_offset;
    uint32_t skb_tail_offset;
    uint32_t skb_end_offset;
    uint32_t skb_head_offset;
    uint32_t skb_data_offset;
    uint32_t skb_users_offset;
    uint32_t skb_destructor_offset;
    uint32_t skb_refdst_offset;
    uint32_t skb_nfct_offset;
    uint32_t skb_active_extensions_offset;
    uint32_t skb_cloned_flags_offset;
    uint32_t shared_info_size;
    uint32_t shared_info_flags_offset;
    uint32_t shared_info_nr_frags_offset;
    uint32_t shared_info_frag_list_offset;
    uint32_t shared_info_dataref_offset;
    uint32_t shared_info_destructor_arg_offset;
    uint32_t shared_info_frags_offset;
    uint32_t skb_frag_size;
    uint32_t skb_frag_page_offset;
    uint32_t skb_frag_len_offset;
    uint32_t skb_frag_offset_offset;
    uint32_t max_skb_frags;
    uint32_t skb_napi_id_offset;
    uint32_t napi_size;
    uint32_t napi_dev_offset;
    uint32_t net_device_size;
    uint32_t net_device_dev_offset;
    uint32_t net_device_phydev_offset;
    uint32_t net_device_dev_addr_offset;
    uint32_t net_device_dev_addr_shadow_offset;
    uint32_t net_device_dev_addrs_offset;
    uint32_t net_device_broadcast_offset;
    uint32_t net_device_addr_len_offset;
    uint32_t netdev_hw_addr_size;
    uint32_t netdev_hw_addr_node_offset;
    uint32_t netdev_hw_addr_list_offset;
    uint32_t netdev_hw_addr_addr_offset;
    uint32_t netdev_hw_addr_addr_size;
    uint32_t netdev_hw_addr_type_offset;
    uint32_t netdev_hw_addr_refcount_offset;
    uint32_t netdev_hw_addr_list_size;
    uint32_t netdev_hw_addr_list_count_offset;
    uint32_t netdev_hw_addr_list_tree_offset;
    uint32_t rb_node_size;
    uint32_t rb_node_parent_color_offset;
    uint32_t rb_node_right_offset;
    uint32_t rb_node_left_offset;
    uint32_t net_skb_pad;
    uint32_t net_ip_align;
    uint32_t l1_cache_bytes;
} driver_compat_linux_skb_layout_t;

typedef struct {
    uint32_t size;
    uint32_t num_queued_offset;
    uint32_t adj_limit_offset;
    uint32_t last_obj_cnt_offset;
    uint32_t limit_offset;
    uint32_t num_completed_offset;
    uint32_t prev_ovlimit_offset;
    uint32_t prev_num_queued_offset;
    uint32_t prev_last_obj_cnt_offset;
    uint32_t lowest_slack_offset;
    uint32_t slack_start_time_offset;
    uint32_t max_limit_offset;
    uint32_t min_limit_offset;
    uint32_t slack_hold_time_offset;
} driver_compat_linux_dql_layout_t;

typedef struct {
    uint32_t napi_size;
    uint32_t napi_poll_list_offset;
    uint32_t napi_state_offset;
    uint32_t napi_defer_hard_irqs_count_offset;
    uint32_t napi_gro_bitmask_offset;
    uint32_t napi_list_owner_offset;
    uint32_t napi_dev_offset;
    uint32_t napi_rx_list_offset;
    uint32_t napi_rx_count_offset;
    uint32_t napi_skb_offset;
    uint32_t napi_id_offset;
    uint32_t gro_max_head;
    uint32_t net_device_size;
    uint32_t net_device_state_offset;
    uint32_t net_device_carrier_up_count_offset;
    uint32_t net_device_carrier_down_count_offset;
    uint32_t net_device_napi_defer_hard_irqs_offset;
    uint32_t net_device_gro_flush_timeout_offset;
    uint32_t state_sched_mask;
    uint32_t state_missed_mask;
    uint32_t state_early_return_mask;
    uint32_t state_clear_mask;
} driver_compat_linux_napi_layout_t;

typedef struct {
    uint32_t qdisc_size;
    uint32_t qdisc_state_offset;
    uint32_t qdisc_next_sched_offset;
    uint32_t qdisc_dequeue_offset;
    uint32_t netdev_queue_size;
    uint32_t netdev_queue_state_offset;
    uint32_t netdev_queue_qdisc_offset;
    uint32_t qdisc_scheduled_bit;
    uint32_t xmit_stopped_mask;
} driver_compat_linux_qdisc_layout_t;

typedef struct {
    uint64_t txq_address;
    uint64_t qdisc_address;
    uint32_t active;
    uint32_t reserved;
} driver_compat_linux_qdisc_schedule_t;

struct driver_compat_linux_shim_binding;
struct driver_compat_linux_group_export;

/* Reserved hostcall-ID window used only by coordinated group exports. */
#define DRIVER_COMPAT_LINUX_GROUP_SHIM_ID_BASE 0x4C5A0000U
#define DRIVER_COMPAT_LINUX_GROUP_SHIM_ID_MAX 64U

typedef struct {
    uint64_t guest_address;
    uint32_t reader_count;
    uint32_t writer_locked;
} driver_compat_linux_rwlock_state_t;

#define DRIVER_COMPAT_LINUX_MMIO_GRANT_NO_BAR UINT32_MAX

/* One independent manifest MMIO capability and its complete physical range.
 * BAR-backed grants also bind the exact BAR slot and BAR-relative page offset.
 * A legacy direct grant uses DRIVER_COMPAT_LINUX_MMIO_GRANT_NO_BAR. */
typedef struct {
    uint64_t physical_base;
    uint32_t cap_handle;
    uint32_t pages;
    uint32_t bar_index;
    uint64_t bar_offset_pages;
} driver_compat_linux_mmio_grant_t;

typedef struct {
    uint64_t requested_physical;
    uint64_t requested_size;
    uint64_t guest_pointer;
    uint32_t mapped_pages;
    uint32_t reference_count;
    uint32_t state;
    uint32_t grant_index;
} driver_compat_linux_mmio_mapping_t;

typedef struct {
    uint64_t owner_generation;
    uint64_t guest_handle;
    uint32_t flags;
    uint32_t active;
} driver_compat_linux_workqueue_t;

typedef struct {
    uint64_t owner_generation;
    uint64_t guest_work_address;
    uint64_t sequence;
    uint64_t deadline_ticks;
    uint64_t delayed_work_address;
    uint32_t callback_entry;
    uint32_t queue_index;
    uint32_t state;
    uint32_t rerun;
    uint32_t rerun_callback_entry;
    uint32_t rerun_queue_index;
    uint32_t delayed;
    uint32_t reserved;
} driver_compat_linux_work_item_t;

#define DRIVER_COMPAT_LINUX_WORK_ITEM_IDLE 0U
#define DRIVER_COMPAT_LINUX_WORK_ITEM_PENDING 1U
#define DRIVER_COMPAT_LINUX_WORK_ITEM_RUNNING 2U
#define DRIVER_COMPAT_LINUX_WORK_ITEM_DELAYED 3U

typedef struct {
    uint64_t owner_generation;
    uint64_t address;
    uint64_t deadline_ticks;
    uint32_t callback_entry;
    uint32_t state;
    uint32_t rearmed;
    uint32_t reserved;
} driver_compat_linux_timer_t;

#define DRIVER_COMPAT_LINUX_TIMER_PENDING 1U
#define DRIVER_COMPAT_LINUX_TIMER_RUNNING 2U

typedef struct {
    /* The DBT image generation that owns this mapping. Zero is invalid. */
    uint64_t owner_generation;
    uint64_t guest_base;
    uint64_t host_base;
    uint64_t iova;
    uint64_t requested_size;
    uint64_t pages;
    uint64_t guest_buffer;
    uint64_t object_cap;
    uint32_t active;
    uint32_t cpu_mapped;
    uint32_t dma_mapped;
    uint32_t region_installed;
    uint32_t mapping_kind;
    uint32_t direction;
    uint32_t ownership_state;
    /* Nonzero when this streaming mapping uses a subrange of the TX bounce
     * pool device mapping instead of its own MemoryObject. */
    uint32_t pooled;
    uint32_t reserved;
} driver_compat_linux_dma_allocation_t;

/* Optional fixed-page bounce pool for device-read (TO_DEVICE) streaming
 * mappings. One MemoryObject mapping supplies many transient TX mappings, so
 * a driver's larger RX ring cannot exhaust the 32-slot capability table and
 * starve TX. used_mask tracks the 64 page subranges. */
#define DRIVER_COMPAT_LINUX_DMA_TX_POOL_MAX_PAGES 64U
typedef struct {
    uint64_t object_cap;
    uint64_t host_base;
    uint64_t iova;
    uint64_t used_mask;
    uint32_t pages;
    uint32_t cpu_mapped;
    uint32_t dma_mapped;
    uint32_t reserved;
} driver_compat_linux_dma_tx_pool_t;

#define DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX 32U
#define DRIVER_COMPAT_LINUX_TEXTSEARCH_NAME_MAX 64U
typedef struct {
    uint64_t owner_generation;
    uint64_t guest_ops;
    uint32_t name_length;
    char name[DRIVER_COMPAT_LINUX_TEXTSEARCH_NAME_MAX];
} driver_compat_linux_textsearch_registration_t;

typedef struct {
    uint64_t owner_generation;
    uint64_t config_address;
    uint64_t ops_address;
} driver_compat_linux_textsearch_config_t;

/* Single-guest-instance runner state.  PCI/MMIO/DMA/IRQ/work/lock/page/
 * firmware entries are keyed by guest address or have single-owner fields and
 * have no member/instance ownership tag.  Do not share this context between
 * multiple guest instances: Linux .ko module groups are disabled for exactly
 * that reason and the shim binding validator rejects group bindings. */
typedef struct {
    uint32_t abi_version;
    uint32_t irq_cap_handle;
    uint32_t linux_irq_number;
    uint32_t service_endpoint_cap_handle;
    uint32_t semaphore_count_offset;
    int32_t endpoint_cap_handle;
    uint32_t handler_offset;
    uint32_t thread_handler_offset;
    uint32_t registered;
    uint32_t callback_active;
    /* Set when the runner bound the manifest IRQ capability at startup so
     * the kernel's driver-startup IRQ deadline is met before the guest driver
     * calls request_threaded_irq(). Guest request_irq/free_irq then only
     * manage the guest handler registration, not the host IRQ binding. */
    uint32_t irq_prebound;
    uint32_t irq_reserved;
    /* Nonzero only while a guest IRQ action/thread handler is executing. */
    uint32_t irq_dispatch_depth;
    uint32_t irq_dispatch_number;
    uint64_t dev_id;
    uint32_t mmio_grant_count;
    uint32_t mmio_reserved2;
    driver_compat_linux_mmio_grant_t mmio_grants[
        DRIVER_COMPAT_LINUX_MMIO_GRANT_MAX];
    driver_compat_linux_mmio_mapping_t mmio_mappings[
        DRIVER_COMPAT_LINUX_MMIO_MAPPING_MAX];
    uint32_t mmio_device_cap_handle;
    uint32_t mmio_reserved3;
    uint32_t pci_enable_references;
    uint32_t pci_memory_decode_enabled;
    uint64_t pci_guest_device;
    uint32_t pci_requested_bars;
    uint32_t pci_resource_reserved;
    uint64_t pci_resource_guest_device;
    uint64_t pci_synthetic_device;
    uint64_t pci_synthetic_bus;
    uint64_t pci_driver_guest_address;
    uint64_t pci_id_table_guest_address;
    uint64_t pci_probe_entry;
    uint64_t pci_remove_entry;
    uint64_t pci_matched_id_guest_address;
    uint32_t pci_driver_registered;
    uint32_t pci_device_bound;
    /* The e1000 import profile only contains pci_enable_wake(..., false)
     * callsites. No wake enable or platform PM callback is modeled. */
    uint32_t pci_wakeup_prepared;
    uint32_t pci_wakeup_enabled;
    uint32_t pci_saved_config_valid;
    uint64_t pci_saved_config_device;
    uint32_t pci_saved_config_space[16];
#ifdef DRIVER_COMPAT_LINUX_HOST_TEST
    uint32_t pci_test_config_space[64];
#endif
    uint32_t pci_irq_vector_count;
    uint32_t pci_irq_vector_mode;
    uint32_t pci_callback_active;
    uint32_t pci_dispatch_depth;
    uint32_t pci_layout_version;
    uint32_t timecounter_callback_active;
    uint32_t pci_legacy_msi_enabled;
    uint32_t pci_legacy_msi_original_irq;
    uint64_t pci_legacy_msi_device;
    uint64_t vmalloc_next_address;
    uint32_t vmalloc_allocation_count;
    uint32_t vmalloc_reserved;
    driver_compat_linux_vmalloc_allocation_t vmalloc_allocations[
        DRIVER_COMPAT_LINUX_VMALLOC_ALLOCATION_MAX];
    uint32_t work_struct_size;
    uint32_t work_struct_data_offset;
    uint32_t work_struct_func_offset;
    uint32_t workqueue_nr_cpus;
    uint32_t workqueue_reserved;
    uint32_t kernel_hz;
    uint32_t delayed_work_size;
    uint32_t delayed_work_work_offset;
    uint32_t delayed_work_timer_offset;
    uint32_t delayed_work_wq_offset;
    uint32_t delayed_work_cpu_offset;
    uint32_t timer_list_size;
    uint32_t timer_list_entry_offset;
    uint32_t timer_list_expires_offset;
    uint32_t timer_list_function_offset;
    uint32_t timer_list_flags_offset;
    uint32_t hlist_node_size;
    uint32_t hlist_node_next_offset;
    uint32_t hlist_node_pprev_offset;
    uint32_t delayed_work_reserved;
    uint64_t monotonic_ticks;
    uint64_t net_ratelimit_begin;
    uint32_t net_ratelimit_remaining;
    uint32_t net_ratelimit_initialized;
    uint8_t rss_key[DRIVER_COMPAT_LINUX_RSS_KEY_SIZE];
    uint32_t rss_key_initialized;
    uint64_t guest_timer_list_head;
    uint64_t timer_runtime_owner_generation;
    uint64_t delayed_work_sequence_next;
    uint32_t delayed_work_count;
    uint32_t delayed_work_runtime_active;
    driver_compat_linux_workqueue_t workqueues[
        DRIVER_COMPAT_LINUX_WORKQUEUE_MAX];
    driver_compat_linux_work_item_t work_items[
        DRIVER_COMPAT_LINUX_WORK_ITEM_MAX];
    driver_compat_linux_timer_t timers[DRIVER_COMPAT_LINUX_TIMER_MAX];
    uint64_t work_sequence_next;
    uint64_t workqueue_handle_next;
    uint64_t active_work_address;
    uint64_t active_work_generation;
    driver_compat_linux_irq_vector_t pci_irq_vectors[
        DRIVER_COMPAT_LINUX_IRQ_VECTOR_MAX];
    const struct driver_compat_linux_shim_binding *active_binding;
    uint32_t virtual_irq_enabled;
    uint32_t spinlock_reserved;
    driver_compat_linux_mutex_state_t mutexes[
        DRIVER_COMPAT_LINUX_MUTEX_MAX];
    driver_compat_linux_spinlock_state_t spinlocks[
        DRIVER_COMPAT_LINUX_SPINLOCK_MAX];
    driver_compat_linux_rwlock_state_t rwlocks[
        DRIVER_COMPAT_LINUX_RWLOCK_MAX];
    uint32_t dma_device_cap_handle;
    uint32_t dma_broker_cap_handle;
    uint32_t dma_max_address_bits;
    uint32_t dma_streaming_address_bits;
    uint32_t dma_coherent_address_bits;
    uint32_t dma_max_segment_size;
    uint32_t dma_active_count;
    uint32_t dma_bus_master_requested;
    uint32_t dma_bus_master_enabled;
    uint64_t dma_guest_device;
    driver_compat_linux_dma_tx_pool_t dma_tx_pool;
    uint64_t guest_page_offset_base;
    uint64_t guest_vmemmap_base;
    /* This DBT profile has no guest Linux kernel image mapping. phys_base is
     * therefore the synthetic zero base; direct-map page conversion uses the
     * pinned PAGE_OFFSET branch, while unknown image pages fail via DMA owner. */
    uint64_t guest_phys_base;
    /* Linux 6.8 randomized kmalloc-cache selector. Seed is read once from
     * SYS_RANDOM_BYTES before module loading and is immutable for this runner. */
    uint64_t random_kmalloc_seed;
    uint32_t random_kmalloc_seed_ready;
    uint32_t random_kmalloc_seed_reserved;
    /* Exact guest offset of the read-only kmalloc_caches pointer table
     * populated by the ELF loader. Zero when the module did not import it. */
    uint64_t guest_kmalloc_caches_address;
    uint32_t guest_page_size;
    uint32_t guest_struct_page_size;
    uint32_t guest_struct_page_flags_offset;
    uint32_t guest_struct_page_mapcount_offset;
    uint32_t guest_struct_page_refcount_offset;
    uint32_t guest_scatterlist_size;
    uint32_t guest_sg_dma_length_offset;
    uint32_t guest_sg_chain_enabled;
    uint32_t guest_ethtool_link_mode_mask_nbits;
    driver_compat_linux_sg_table_allocation_t sg_table_allocations[
        DRIVER_COMPAT_LINUX_SG_TABLE_ALLOCATION_MAX];
    driver_compat_linux_dma_allocation_t dma_allocations[
        DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX];
    driver_compat_linux_page_allocation_t page_allocations[
        DRIVER_COMPAT_LINUX_PAGE_ALLOCATION_MAX];
    uint32_t page_frag_count;
    uint32_t page_frag_reserved;
    driver_compat_linux_page_frag_t page_frags[
        DRIVER_COMPAT_LINUX_PAGE_FRAG_MAX];
    driver_compat_linux_skb_layout_t guest_skb_layout;
    driver_compat_linux_dql_layout_t guest_dql_layout;
    driver_compat_linux_qdisc_layout_t guest_qdisc_layout;
    driver_compat_linux_napi_layout_t guest_napi_layout;
    uint32_t qdisc_schedule_count;
    uint32_t qdisc_schedule_reserved;
    driver_compat_linux_qdisc_schedule_t qdisc_schedules[
        DRIVER_COMPAT_LINUX_QDISC_SCHEDULE_MAX];
    uint32_t netdev_lifecycle_state;
    uint32_t netdev_lifecycle_reserved;
    uint32_t netdev_lifecycle_count;
    uint32_t netdev_lifecycle_table_reserved;
    uint64_t dev_driver_string_empty;
    driver_compat_linux_netdev_lifecycle_t netdev_lifecycles[
        DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_MAX];
    uint32_t skb_allocation_count;
    uint32_t skb_reserved;
    driver_compat_linux_skb_allocation_t skb_allocations[
        DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX];
    uint32_t firmware_map_count;
    uint32_t firmware_request_count;
    driver_compat_linux_firmware_map_t firmware_maps[
        DRIVER_COMPAT_LINUX_FIRMWARE_MAP_MAX];
    driver_compat_linux_firmware_request_t firmware_requests[
        DRIVER_COMPAT_LINUX_FIRMWARE_REQUEST_MAX];
    uint32_t devm_allocation_count;
    uint32_t devm_reserved;
    driver_compat_linux_devm_allocation_t devm_allocations[
        DRIVER_COMPAT_LINUX_DEVM_ALLOCATION_MAX];
    driver_compat_linux_netdev_bridge_t netdev_bridge;
    /* Guest addresses are meaningful only in their owning image. */
    driver_compat_linux_textsearch_registration_t textsearch[
        DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX];
    driver_compat_linux_textsearch_config_t textsearch_configs[
        DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX];
    uint32_t textsearch_callback_active;
    /* Optional cooperative heap. Module groups remain disabled until all
     * other shared memory and resource ownership rules are implemented. */
    driver_compat_x64_shared_heap_t *shared_heap;
} driver_compat_linux_runner_context_t;

/* State record helpers are public so host tests can exercise constructor and
 * destructor invariants independently of guest-memory allocation. */
int driver_compat_linux_page_frag_record_create(
    driver_compat_linux_runner_context_t *runner, uint64_t base_address,
    uint64_t page_handle, uint32_t fragment_size,
    uint32_t page_allocation_slot);
int driver_compat_linux_page_frag_record_destroy(
    driver_compat_linux_runner_context_t *runner, uint64_t base_address);
int driver_compat_linux_page_frag_dma_map(
    driver_compat_linux_runner_context_t *runner, uint64_t base_address,
    uint64_t dma_address, uint32_t offset, uint32_t size,
    uint32_t direction, uint32_t attrs);
int driver_compat_linux_page_frag_dma_unmap(
    driver_compat_linux_runner_context_t *runner, uint64_t dma_address);

typedef struct {
    const char *name;
    uint32_t name_length;
    uint32_t shim_id;
    driver_compat_x64_hostcall_handler_t handler;
} driver_compat_linux_shim_export_t;

typedef struct {
    const char *name;
    uint32_t name_length;
} driver_compat_linux_weak_absent_symbol_t;

typedef struct {
    const char *name;
    uint32_t name_length;
    uint32_t crc;
    uint32_t flags;
    const char *name_space;
    uint32_t namespace_length;
    /* Offset from the target kernel's __per_cpu_start, or NOT_PERCPU. */
    uint32_t percpu_offset;
} driver_compat_linux_kernel_symbol_crc_t;

typedef struct {
    uint32_t size;
    uint32_t vendor;
    uint32_t device;
    uint32_t subvendor;
    uint32_t subdevice;
    uint32_t class_code;
    uint32_t class_mask;
    uint32_t driver_data;
    /* UINT32_MAX when this field is absent in the pinned target kernel. */
    uint32_t override_only;
} driver_compat_linux_pci_device_id_layout_t;

typedef struct {
    uint32_t size;
    uint32_t name;
    uint32_t id_table;
    uint32_t probe;
    uint32_t remove;
} driver_compat_linux_pci_driver_layout_t;

typedef struct {
    uint32_t size;
    uint32_t dev;
    uint32_t bus;
    uint32_t devfn;
    uint32_t vendor;
    uint32_t device;
    uint32_t subsystem_vendor;
    uint32_t subsystem_device;
    uint32_t class_code;
    uint32_t revision;
    uint32_t irq;
    uint32_t resource;
} driver_compat_linux_pci_dev_layout_t;

typedef struct {
    uint32_t size;
    uint32_t parent;
    uint32_t bus;
    uint32_t driver;
    uint32_t driver_data;
    uint32_t class;
    uint32_t kobj;
    uint32_t init_name;
} driver_compat_linux_device_layout_t;

typedef struct {
    uint32_t size;
    uint32_t name;
} driver_compat_linux_kobject_layout_t;

typedef struct {
    uint32_t size;
    uint32_t name;
    uint32_t bus;
} driver_compat_linux_device_driver_layout_t;

typedef struct {
    uint32_t size;
    uint32_t name;
} driver_compat_linux_bus_type_layout_t;

typedef struct {
    uint32_t size;
    uint32_t name;
} driver_compat_linux_class_layout_t;

typedef struct {
    uint32_t size;
    uint32_t number;
} driver_compat_linux_pci_bus_layout_t;

typedef struct {
    uint32_t size;
    uint32_t start;
    uint32_t end;
    uint32_t flags;
} driver_compat_linux_resource_layout_t;

/* Profile-pinned offsets attributed to one target vmlinux BTF digest. The
 * optional PCI registration shim accepts synthetic guest objects only when
 * every required layout is validated against this exact profile. */
typedef struct {
    uint32_t version;
    uint32_t reserved;
    uint8_t source_btf_sha256[32];
    driver_compat_linux_pci_device_id_layout_t pci_device_id;
    driver_compat_linux_pci_driver_layout_t pci_driver;
    driver_compat_linux_pci_dev_layout_t pci_dev;
    driver_compat_linux_device_layout_t device;
    driver_compat_linux_kobject_layout_t kobject;
    driver_compat_linux_device_driver_layout_t device_driver;
    driver_compat_linux_bus_type_layout_t bus_type;
    driver_compat_linux_class_layout_t class;
    driver_compat_linux_pci_bus_layout_t pci_bus;
    driver_compat_linux_resource_layout_t resource;
} driver_compat_linux_pci_layout_t;

/* One immutable import personality for one exact Linux module build profile.
 * Built-in bounded memory and guest-heap helpers are always present.
 * profile_id must be stable and unique among profiles in the running OS. */
typedef struct {
    uint32_t struct_size;
    uint32_t registry_abi_version;
    uint64_t profile_id;
    const char *vermagic;
    uint32_t vermagic_length;
    const driver_compat_linux_shim_export_t *exports;
    uint32_t export_count;
    /* Sorted by name; generated from Module.symvers and must cover every
     * version record in admitted modules, including export policy metadata. */
    const driver_compat_linux_kernel_symbol_crc_t *kernel_symbol_crcs;
    uint32_t kernel_symbol_crc_count;
    /* Hashes and sorted weak-absence entries generated together from the
     * exact module and complete target Module.symvers. The loader verifies
     * the actual module digest before allowing this evidence to resolve. */
    uint8_t module_image_sha256[32];
    uint8_t module_symvers_sha256[32];
    const driver_compat_linux_weak_absent_symbol_t *weak_absent_symbols;
    uint32_t weak_absent_symbol_count;
    /* Exact __per_cpu_end - __per_cpu_start from the target System.map. */
    uint32_t kernel_percpu_size;
    /* Exact target x86-64 page_offset_base and vmemmap_base values. */
    uint64_t kernel_page_offset_base;
    uint64_t kernel_vmemmap_base;
    uint64_t kernel_phys_base;
    /* Exact target sizeof(struct page); zero disables page-based DMA. */
    uint32_t kernel_struct_page_size;
    /* Exact target offsets; UINT32_MAX disables alloc_pages descriptors. */
    uint32_t kernel_struct_page_flags_offset;
    uint32_t kernel_struct_page_mapcount_offset;
    uint32_t kernel_struct_page_refcount_offset;
    /* Exact x86-64 sizeof(struct scatterlist) and dma_length offset; zero
     * size disables SG initialization and DMA. Page DMA also needs the
     * struct-page stride above. */
    uint32_t kernel_scatterlist_size;
    uint32_t kernel_sg_dma_length_offset;
    uint32_t kernel_sg_chain_enabled;
    driver_compat_linux_pci_layout_t kernel_pci_layout;
    /* Exact target configuration and BTF data for bounded workqueue support. */
    uint32_t kernel_workqueue_nr_cpus;
    uint32_t kernel_work_struct_size;
    uint32_t kernel_work_struct_data_offset;
    uint32_t kernel_work_struct_func_offset;
    uint32_t kernel_hz;
    uint32_t kernel_delayed_work_size;
    uint32_t kernel_delayed_work_work_offset;
    uint32_t kernel_delayed_work_timer_offset;
    uint32_t kernel_delayed_work_wq_offset;
    uint32_t kernel_delayed_work_cpu_offset;
    uint32_t kernel_timer_list_size;
    uint32_t kernel_timer_list_entry_offset;
    uint32_t kernel_timer_list_expires_offset;
    uint32_t kernel_timer_list_function_offset;
    uint32_t kernel_timer_list_flags_offset;
    uint32_t kernel_hlist_node_size;
    uint32_t kernel_hlist_node_next_offset;
    uint32_t kernel_hlist_node_pprev_offset;
    /* Exact __ETHTOOL_LINK_MODE_MASK_NBITS from this target's compiled UAPI. */
    uint32_t kernel_ethtool_link_mode_mask_nbits;
    driver_compat_linux_skb_layout_t kernel_skb_layout;
    driver_compat_linux_dql_layout_t kernel_dql_layout;
    driver_compat_linux_qdisc_layout_t kernel_qdisc_layout;
    driver_compat_linux_napi_layout_t kernel_napi_layout;
} driver_compat_linux_shim_profile_t;

/* Keep one binding per driver. The profile and its export table must remain
 * immutable and alive until the guest is stopped and destroyed. */
typedef struct driver_compat_linux_shim_binding {
    const driver_compat_linux_shim_profile_t *profile;
    void *driver_context;
    uint64_t profile_id;
    uint32_t registry_abi_version;
    /* Optional coordinated module-group binding. A normal single-module
     * binding leaves every field below zero. */
    uint32_t group_module_index;
    uint32_t group_module_count;
    const struct driver_compat_linux_group_export *group_exports;
    uint32_t group_export_count;
    uint32_t group_reserved;
    driver_compat_x64_hostcall_handler_t group_export_handler;
    void *group_export_context;
} driver_compat_linux_shim_binding_t;

typedef enum {
    DRIVER_COMPAT_LINUX_MODULE_EMPTY = 0,
    DRIVER_COMPAT_LINUX_MODULE_LOADED,
    DRIVER_COMPAT_LINUX_MODULE_INITIALIZING,
    DRIVER_COMPAT_LINUX_MODULE_ACTIVE,
    DRIVER_COMPAT_LINUX_MODULE_STOPPING,
    DRIVER_COMPAT_LINUX_MODULE_CALLBACK_RUNNING,
    DRIVER_COMPAT_LINUX_MODULE_STOPPED,
    DRIVER_COMPAT_LINUX_MODULE_FAILED,
} driver_compat_linux_module_state_t;

typedef enum {
    DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR = -1,
    DRIVER_COMPAT_LINUX_MODULE_STEP_YIELDED = 0,
    DRIVER_COMPAT_LINUX_MODULE_STEP_INITIALIZED = 1,
    DRIVER_COMPAT_LINUX_MODULE_STEP_STOPPED = 2,
    DRIVER_COMPAT_LINUX_MODULE_STEP_FAILED = 3,
    DRIVER_COMPAT_LINUX_MODULE_STEP_CALLBACK_COMPLETE = 4,
} driver_compat_linux_module_step_result_t;

#define DRIVER_COMPAT_LINUX_MODULE_INIT {0}

/* Lifecycle wrapper for one loaded module. Keep one per driver; serialize all
 * operations and retain the referenced guest instance and profile. */
typedef struct {
    driver_compat_linux_shim_binding_t binding;
    driver_compat_x64_instance_t *instance;
    uint32_t init_entry;
    uint32_t exit_entry;
    int32_t init_status;
    uint32_t state;
    uint64_t callback_status;
    uint32_t callback_result_ready;
    uint32_t reserved;
    driver_compat_elf64_image_info_t image_info;
} driver_compat_linux_module_t;

int driver_compat_linux_shim_binding_init(
    driver_compat_linux_shim_binding_t *binding,
    const driver_compat_linux_shim_profile_t *profile,
    void *driver_context);

/* Build a link-time policy using the same exact-kernel import checks as the
 * single-module loader. This does not grant a group runtime device authority. */
int driver_compat_linux_shim_link_policy_init(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_linux_link_policy_t *policy);
/* Bind exactly one 64-bit seed returned by SYS_RANDOM_BYTES. Any short or
 * failed CSPRNG read fails closed; seed value zero remains a valid random draw. */
int driver_compat_linux_shim_set_kmalloc_seed(
    driver_compat_linux_runner_context_t *runner, uint64_t seed,
    int64_t bytes_received);

/* Load only modules whose exact .modinfo vermagic matches the bound profile.
 * A weak unresolved import is allowed only when a packaged absence manifest
 * names it, its exact module bytes pass the generated SHA-256 check, and the
 * ELF loader confirms STB_WEAK. Other unknown/policy-denied imports fail. */
int driver_compat_linux_shim_load_instance(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance, const uint8_t *file,
    uint64_t file_size, uint8_t *code_scratch, uint32_t code_capacity,
    uint8_t *data_scratch, uint32_t data_capacity,
    driver_compat_elf64_image_info_t *image_info);

/* Service the current pending hostcall only through the same profile that
 * was bound to this guest at load time. */
int driver_compat_linux_shim_dispatch_hostcall(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance);

/* Revoke the runner's remaining MMIO lease after the guest exit hook has
 * halted. A driver may omit iounmap; orderly guest teardown still revokes it. */
int driver_compat_linux_shim_cleanup_mmio(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance);

/* Disable bus mastering and memory decoding left enabled by the PCI shim after
 * the guest exit hook has halted. */
int driver_compat_linux_shim_cleanup_pci(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance);

/* Disable DMA before revoking every remaining coherent allocation at orderly
 * driver exit. Failed cleanup leaves the runner to fail closed and exit. */
int driver_compat_linux_shim_cleanup_dma(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance);
/* Initialize the optional TO_DEVICE bounce pool while the runner is trusted
 * and before the driver can fill the capability table with RX mappings. */
int driver_compat_linux_shim_dma_tx_pool_init(
    driver_compat_linux_runner_context_t *runner, uint32_t pages);

/* Release all remaining device-managed guest heap allocations after the
 * driver's exit callback. Device-scoped PCI unbind normally releases them
 * earlier; this final pass fails closed on corrupt accounting. */
int driver_compat_linux_shim_cleanup_devm(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance);

int driver_compat_linux_shim_cleanup_textsearch(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance);

/* Load and retain the exact verified init/exit entries for one module. The
 * module and guest must be initialized with their *_INIT macros. */
int driver_compat_linux_module_load(
    driver_compat_linux_module_t *module,
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance, const uint8_t *file,
    uint64_t file_size, uint8_t *code_scratch, uint32_t code_capacity,
    uint8_t *data_scratch, uint32_t data_capacity);

int driver_compat_linux_module_start(
    driver_compat_linux_module_t *module, uint64_t fuel);

/* Run at most one verified DBT block, dispatching a pending shim call before
 * yielding. Initialization and exit hooks execute under separate fuel caps. */
driver_compat_linux_module_step_result_t driver_compat_linux_module_step(
    driver_compat_linux_module_t *module);

/* Start one serialized SysV callback inside an active guest. The entry must
 * be an instruction boundary in the driver's executable image, never a
 * synthetic hostcall thunk. Callback arguments use RDI, RSI, RDX, RCX, R8,
 * and R9; module globals and heap survive while the private stack is reset. */
int driver_compat_linux_module_invoke_callback(
    driver_compat_linux_module_t *module, uint32_t entry_offset,
    const uint64_t arguments[6], uint64_t fuel);

/* Consume the return value after STEP_CALLBACK_COMPLETE. */
int driver_compat_linux_module_take_callback_result(
    driver_compat_linux_module_t *module, uint64_t *result_out);

/* Serialize one trusted work_struct callback from the host tracked FIFO. */
int driver_compat_linux_shim_take_work(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance, uint64_t *work_address_out,
    uint32_t *callback_entry_out);
int driver_compat_linux_shim_complete_work(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance, uint64_t work_address);
/* Timer callbacks use the same serialized guest callback execution path. */
int driver_compat_linux_shim_take_timer_at(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance, uint64_t now_ticks,
    uint64_t *timer_address_out, uint32_t *callback_entry_out);
int driver_compat_linux_shim_complete_timer(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance, uint64_t timer_address);
int driver_compat_linux_shim_service_timers(
    const driver_compat_linux_shim_binding_t *binding,
    const driver_compat_x64_instance_t *instance);
int driver_compat_linux_shim_service_timers_at(
    const driver_compat_linux_shim_binding_t *binding,
    const driver_compat_x64_instance_t *instance, uint64_t now_ticks);
/* Service the bounded, serialized NAPI queue created by __napi_schedule. */
int driver_compat_linux_shim_take_napi(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance, uint64_t *napi_address_out,
    uint32_t *poll_entry_out, uint32_t *budget_out);
int driver_compat_linux_shim_complete_napi(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance, uint64_t napi_address,
    uint32_t work_done);
/* Build one tracked private linear skb in the guest from a native Ethernet
 * frame and bind it to a registered guest net_device. The runner uses this
 * to hand an OS TX frame to Linux ndo_start_xmit(). The returned skb remains
 * owned by the guest driver after a successful callback. */
int driver_compat_linux_shim_build_tx_skb(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance, uint64_t netdev_address,
    const uint8_t *frame, uint32_t length, uint64_t *skb_address_out);
/* Discard a TX skb that an ndo_start_xmit callback returned as busy without
 * consuming it. */
int driver_compat_linux_shim_discard_tx_skb(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance, uint64_t skb_address);
int driver_compat_linux_shim_workqueues_quiescent(
    const driver_compat_linux_shim_binding_t *binding);
/* Release the guest-private timer-list head after all work and timers stop. */
int driver_compat_linux_shim_cleanup_timer_runtime(
    const driver_compat_linux_shim_binding_t *binding,
    const driver_compat_x64_instance_t *instance);

/* x86-64 hosts may execute translator-generated blocks from the current
 * address space. Unsupported blocks fall back to the checked interpreter. */
driver_compat_linux_module_step_result_t
driver_compat_linux_module_step_native(
    driver_compat_linux_module_t *module,
    driver_compat_code_cache_t *cache, uint8_t *generated_buffer,
    uint32_t buffer_capacity, uint64_t broker_cap,
    uint64_t staging_address, uint64_t code_address);

int driver_compat_linux_module_stop(
    driver_compat_linux_module_t *module, uint64_t fuel);

/* Destroy only a module that is not active or running a lifecycle hook. */
int driver_compat_linux_module_destroy(
    driver_compat_linux_module_t *module);

/* Forcefully erase any module state after the manager has removed it from the
 * scheduler and serialized against step/hostcall execution. */
int driver_compat_linux_module_abort(
    driver_compat_linux_module_t *module);

#endif
