#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>

#include <rte_eal.h>
#include <rte_eth_ring.h>
#include <rte_ethdev.h>
#include <rte_errno.h>
#include <rte_launch.h>
#include <rte_lcore.h>
#include <rte_mbuf.h>
#include <rte_ring.h>

static int worker_check(void *opaque)
{
	unsigned int expected = *(const unsigned int *)opaque;
	return rte_lcore_id() == expected ? 0 : -1;
}

int main(void)
{
	if ((mkdir("/var", 0755) != 0 && errno != EEXIST) ||
	    (mkdir("/var/run", 0755) != 0 && errno != EEXIST) ||
	    (mkdir("/var/run/dpdk", 0755) != 0 && errno != EEXIST)) {
		fprintf(stderr, "DPDK runtime directory creation failed: errno=%d\n",
			errno);
		return 5;
	}
	char *eal_argv[] = {
		"dpdk-eal-smoke", "--no-pci", "--no-huge", "--no-shconf",
		"--no-telemetry", NULL
	};
	int consumed = rte_eal_init(5, eal_argv);
	if (consumed < 0) {
		fprintf(stderr, "DPDK EAL init failed: rte_errno=%d\n", rte_errno);
		return 1;
	}

	unsigned int count = rte_lcore_count();
	unsigned int main_lcore = rte_get_main_lcore();
	if (count < 2 || main_lcore >= RTE_MAX_LCORE) {
		fprintf(stderr, "DPDK EAL lcore configuration invalid: count=%u main=%u\n",
			count, main_lcore);
		return 2;
	}

	unsigned int worker = RTE_MAX_LCORE;
	RTE_LCORE_FOREACH_WORKER(worker) {
		break;
	}
	if (worker >= RTE_MAX_LCORE ||
	    rte_eal_remote_launch(worker_check, &worker, worker) != 0 ||
	    rte_eal_wait_lcore(worker) != 0) {
		fprintf(stderr, "DPDK EAL worker launch/join failed\n");
		return 3;
	}

	struct rte_ring *packet_ring = rte_ring_create(
		"dpdk_eal_smoke_ring", 64, SOCKET_ID_ANY,
		RING_F_SP_ENQ | RING_F_SC_DEQ);
	if (!packet_ring) {
		fprintf(stderr, "DPDK ring allocation failed: rte_errno=%d\n",
			rte_errno);
		return 6;
	}
	int port = rte_eth_from_ring(packet_ring);
	if (port < 0) {
		fprintf(stderr, "DPDK ring PMD creation failed: rte_errno=%d\n",
			rte_errno);
		return 7;
	}
	struct rte_eth_conf port_config = {0};
	struct rte_mempool *pool = rte_pktmbuf_pool_create(
		"dpdk_eal_smoke_pool", 64, 0, 0, RTE_MBUF_DEFAULT_BUF_SIZE,
		rte_socket_id());
	if (!pool || rte_eth_dev_configure((uint16_t)port, 1, 1,
						  &port_config) != 0 ||
	    rte_eth_rx_queue_setup((uint16_t)port, 0, 32, rte_socket_id(),
				   NULL, pool) != 0 ||
	    rte_eth_tx_queue_setup((uint16_t)port, 0, 32, rte_socket_id(),
				   NULL) != 0 ||
	    rte_eth_dev_start((uint16_t)port) != 0) {
		fprintf(stderr, "DPDK ring port setup failed: rte_errno=%d\n",
			rte_errno);
		return 8;
	}

	struct rte_mbuf *packet = rte_pktmbuf_alloc(pool);
	if (!packet) {
		fprintf(stderr, "DPDK packet allocation failed\n");
		return 9;
	}
	const uint32_t packet_size = 64;
	uint8_t *payload = (uint8_t *)rte_pktmbuf_append(packet, packet_size);
	if (!payload) {
		fprintf(stderr, "DPDK packet append failed\n");
		return 10;
	}
	for (uint32_t i = 0; i < packet_size; ++i)
		payload[i] = (uint8_t)(i ^ 0xa5U);
	struct rte_mbuf *tx_packets[] = {packet};
	if (rte_eth_tx_burst((uint16_t)port, 0, tx_packets, 1) != 1) {
		fprintf(stderr, "DPDK ring TX burst failed\n");
		return 11;
	}
	struct rte_mbuf *rx_packet = NULL;
	if (rte_eth_rx_burst((uint16_t)port, 0, &rx_packet, 1) != 1 ||
	    !rx_packet || rx_packet->pkt_len != packet_size) {
		fprintf(stderr, "DPDK ring RX burst failed\n");
		return 12;
	}
	const uint8_t *rx_payload = rte_pktmbuf_mtod(rx_packet, const uint8_t *);
	for (uint32_t i = 0; i < packet_size; ++i) {
		if (rx_payload[i] != (uint8_t)(i ^ 0xa5U)) {
			fprintf(stderr, "DPDK ring packet data mismatch at %u\n", i);
			return 13;
		}
	}
	rte_pktmbuf_free(rx_packet);
	(void)rte_eth_dev_stop((uint16_t)port);
	if (rte_eth_dev_close((uint16_t)port) != 0) {
		fprintf(stderr, "DPDK ring port close failed: rte_errno=%d\n",
			rte_errno);
		return 14;
	}
	rte_mempool_free(pool);
	rte_ring_free(packet_ring);
	puts("DPDK ring PMD TX/RX payload PASS");

	if (rte_eal_cleanup() != 0) {
		fprintf(stderr, "DPDK EAL cleanup failed\n");
		return 4;
	}
	puts("DPDK EAL init/lcore/worker/cleanup PASS");
	return 0;
}
