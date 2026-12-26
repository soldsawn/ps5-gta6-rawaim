PS5_PAYLOAD_SDK ?= /opt/ps5-payload-sdk
include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk

CFLAGS := -Wall -Wextra -O2

all:
	$(CC) $(CFLAGS) -o rawaim-probe.elf probe.c

kbm:
	$(CC) $(CFLAGS) -o kbm-probe.elf probe_kbm.c

kbm2:
	$(CC) $(CFLAGS) -o kbm-probe2.elf probe_kbm2.c

kbm3:
	$(CC) $(CFLAGS) -o kbm-probe3.elf probe_kbm3.c

veh:
	$(CC) $(CFLAGS) -o veh-probe.elf probe_veh.c

gyro:
	$(CC) $(CFLAGS) -o gyro-probe.elf probe_gyro.c

memread:
	$(CC) $(CFLAGS) -o memread-probe.elf probe_memread.c

clean:
	rm -f rawaim-probe.elf kbm-probe.elf kbm-probe2.elf kbm-probe3.elf veh-probe.elf gyro-probe.elf memread-probe.elf
