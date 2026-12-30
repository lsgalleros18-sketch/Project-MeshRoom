CC ?= cc
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -I../../../.pio/packages/framework-espidf/components/freertos/FreeRTOS-Kernel/include

.PHONY: test clean
test: test_protocol test_manager test_dns test_storage test_archive test_sdtest test_filter test_crypto test_radio test_relay test_ratelimit test_auth test_mesh test_neighbour test_airtime test_identity test_outbox test_hold test_route test_mailbox test_schedule test_rtc test_counter

test_protocol: test_protocol.c ../../src/mesh_protocol.c ../../src/mesh_protocol.h ../../src/mesh_route.c ../../src/mesh_crypto.c mesh_crypto_double.c
	$(CC) $(CFLAGS) -I../../src test_protocol.c ../../src/mesh_protocol.c ../../src/mesh_route.c ../../src/mesh_crypto.c mesh_crypto_double.c -o $@
	./$@

test_manager: test_manager.c ../../src/mesh_protocol.c ../../src/mesh_manager.c ../../src/mesh_route.c ../../src/mesh_crypto.c mesh_crypto_double.c
	$(CC) $(CFLAGS) -I../../src test_manager.c ../../src/mesh_protocol.c ../../src/mesh_manager.c ../../src/mesh_route.c ../../src/mesh_crypto.c mesh_crypto_double.c -o $@
	./$@

test_dns: test_dns.c ../../src/mesh_dns.c ../../src/mesh_dns.h
	$(CC) $(CFLAGS) -I../../src test_dns.c ../../src/mesh_dns.c -o $@
	./$@

test_storage: test_storage.c ../../src/mesh_storage_format.c ../../src/mesh_protocol.c ../../src/mesh_route.c ../../src/mesh_crypto.c mesh_crypto_double.c
	$(CC) $(CFLAGS) -I. -I../../src test_storage.c ../../src/mesh_storage_format.c ../../src/mesh_protocol.c ../../src/mesh_route.c ../../src/mesh_crypto.c mesh_crypto_double.c -o $@
	./$@

test_archive: test_archive.c ../../src/mesh_archive.c ../../src/mesh_archive.h ../../src/mesh_storage_format.c ../../src/mesh_protocol.c ../../src/mesh_route.c ../../src/mesh_crypto.c mesh_crypto_double.c
	$(CC) $(CFLAGS) -I. -I../../src test_archive.c ../../src/mesh_archive.c ../../src/mesh_storage_format.c ../../src/mesh_protocol.c ../../src/mesh_route.c ../../src/mesh_crypto.c mesh_crypto_double.c -o $@
	./$@

test_sdtest: test_sdtest.c ../../src/mesh_sdtest_core.c
	$(CC) $(CFLAGS) -I../../src test_sdtest.c ../../src/mesh_sdtest_core.c -o $@
	./$@

test_filter: test_filter.c ../../src/mesh_filter.c ../../src/mesh_filter.h
	$(CC) $(CFLAGS) -I../../src test_filter.c ../../src/mesh_filter.c -o $@
	./$@

test_radio: test_radio.c ../../src/mesh_radio.c ../../src/mesh_radio.h
	$(CC) $(CFLAGS) -I. -I../../src test_radio.c ../../src/mesh_radio.c -o $@
	./$@

test_crypto: test_crypto.c ../../src/mesh_crypto.c ../../src/mesh_crypto.h mesh_crypto_double.c ../../src/mesh_protocol.c ../../src/mesh_route.c
	$(CC) $(CFLAGS) -I../../src test_crypto.c ../../src/mesh_crypto.c ../../src/mesh_protocol.c ../../src/mesh_route.c mesh_crypto_double.c -o $@
	./$@

test_relay: test_relay.c ../../src/mesh_relay.c ../../src/mesh_relay.h ../../src/mesh_protocol.h
	$(CC) $(CFLAGS) -I../../src test_relay.c ../../src/mesh_relay.c -o $@
	./$@

test_auth: test_auth.c ../../src/mesh_auth.c ../../src/mesh_auth.h
	$(CC) $(CFLAGS) -I../../src test_auth.c ../../src/mesh_auth.c -o $@
	./$@

test_ratelimit: test_ratelimit.c ../../src/mesh_ratelimit.c ../../src/mesh_ratelimit.h
	$(CC) $(CFLAGS) -I../../src test_ratelimit.c ../../src/mesh_ratelimit.c -o $@
	./$@

test_mesh: test_mesh.c mock_radio.c mock_radio.h ../../src/mesh_node.c ../../src/mesh_neighbour.c ../../src/mesh_relay.c ../../src/mesh_filter.c ../../src/mesh_protocol.c ../../src/mesh_crypto.c ../../src/mesh_route.c mesh_crypto_double.c
	$(CC) $(CFLAGS) -I. -I../../src test_mesh.c mock_radio.c ../../src/mesh_node.c ../../src/mesh_neighbour.c ../../src/mesh_relay.c ../../src/mesh_filter.c ../../src/mesh_protocol.c ../../src/mesh_crypto.c ../../src/mesh_route.c mesh_crypto_double.c -o $@
	./$@

test_neighbour: test_neighbour.c ../../src/mesh_neighbour.c ../../src/mesh_neighbour.h
	$(CC) $(CFLAGS) -I../../src test_neighbour.c ../../src/mesh_neighbour.c -o $@
	./$@

test_airtime: test_airtime.c ../../src/mesh_airtime.c ../../src/mesh_airtime.h
	$(CC) $(CFLAGS) -I../../src test_airtime.c ../../src/mesh_airtime.c -o $@
	./$@

test_identity: test_identity.c ../../src/mesh_identity.c ../../src/mesh_identity.h ../../src/mesh_protocol.h
	$(CC) $(CFLAGS) -I../../src test_identity.c ../../src/mesh_identity.c -o $@
	./$@

test_outbox: test_outbox.c ../../src/mesh_outbox.c ../../src/mesh_outbox.h ../../src/mesh_protocol.h
	$(CC) $(CFLAGS) -I../../src test_outbox.c ../../src/mesh_outbox.c -o $@
	./$@

test_mailbox: test_mailbox.c ../../src/mesh_mailbox.c ../../src/mesh_mailbox.h ../../src/mesh_protocol.h
	$(CC) $(CFLAGS) -I../../src test_mailbox.c ../../src/mesh_mailbox.c -o $@
	./$@

test_hold: test_hold.c ../../src/mesh_hold.c ../../src/mesh_hold.h ../../src/mesh_protocol.h
	$(CC) $(CFLAGS) -I../../src test_hold.c ../../src/mesh_hold.c -o $@
	./$@

test_schedule: test_schedule.c ../../src/mesh_schedule.c ../../src/mesh_schedule.h
	$(CC) $(CFLAGS) -I../../src test_schedule.c ../../src/mesh_schedule.c -o $@
	./$@

test_rtc: test_rtc.c ../../src/mesh_rtc.h
	$(CC) $(CFLAGS) -I../../src test_rtc.c -o $@
	./$@

test_route: test_route.c ../../src/mesh_route.c ../../src/mesh_route.h ../../src/mesh_protocol.c ../../src/mesh_crypto.c mesh_crypto_double.c
	$(CC) $(CFLAGS) -I../../src test_route.c ../../src/mesh_route.c ../../src/mesh_protocol.c ../../src/mesh_crypto.c mesh_crypto_double.c -o $@
	./$@

test_counter: test_counter.c fake_nvs.c ../../src/persistence/counter_store.c ../../src/persistence/counter_store.h ../../src/mesh_filter.h
	$(CC) $(CFLAGS) -I. -I../../src test_counter.c fake_nvs.c ../../src/persistence/counter_store.c ../../src/mesh_filter.c -o $@
	./$@

clean:
	rm -f test_protocol test_manager test_dns test_storage test_sdtest test_filter test_crypto test_radio test_relay test_ratelimit test_auth test_mesh test_neighbour test_airtime test_identity test_outbox test_hold test_route test_mailbox test_schedule test_rtc test_counter