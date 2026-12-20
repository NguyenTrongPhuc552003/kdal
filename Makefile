# KDAL - kbuild Makefile for the out-of-tree kernel module.
#
# Usage:
#   make                 - build the kdal.ko kernel module
#   make clean           - remove kbuild artifacts
#
# For all userspace builds (kdalc, kdality, tests, etc.),
# use CMake instead:
#   cmake --preset release
#   cmake --build --preset release --target <name>
#   ./scripts/dev/build.sh --variant release <target>
#
# See: cmake --build --preset release --target help

KDIR ?= /lib/modules/$(shell uname -r)/build
PWD  := $(shell pwd)

.PHONY: all clean

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean

# ── kbuild object list ────────────────────────────────────────────────

obj-m += kdal.o

# Out of tree, the kernel's Kconfig never sees ./Kconfig, so these options
# are unset; default them as Kconfig does. Either can be turned off on the
# command line (make CONFIG_KDAL_QEMU_BACKEND=n CONFIG_KDAL_EXAMPLE_DRIVERS=n);
# the C code sees KDAL_QEMU_BACKEND and KDAL_EXAMPLE_DRIVERS
# (docs/optional-backend-20261219.md). The example drivers take their
# rings from the QEMU backend, so they need it. In tree, Kconfig defines
# CONFIG_KDAL and leaves an option set to n undefined: no defaults there
# (R2-K1, docs/r2-minors-20261220.md).
ifndef CONFIG_KDAL
CONFIG_KDAL_QEMU_BACKEND ?= y
CONFIG_KDAL_EXAMPLE_DRIVERS ?= y
endif
ifeq ($(CONFIG_KDAL_EXAMPLE_DRIVERS),y)
ifneq ($(CONFIG_KDAL_QEMU_BACKEND),y)
$(error CONFIG_KDAL_EXAMPLE_DRIVERS=y needs CONFIG_KDAL_QEMU_BACKEND=y)
endif
endif
ccflags-$(CONFIG_KDAL_QEMU_BACKEND) += -DKDAL_QEMU_BACKEND
ccflags-$(CONFIG_KDAL_EXAMPLE_DRIVERS) += -DKDAL_EXAMPLE_DRIVERS

kdal-y := \
	src/core/module.o \
	src/core/kdal.o \
	src/core/chardev.o \
	src/core/debugfs.o \
	src/core/registry.o \
	src/core/event.o \
	src/core/power.o \
	src/core/demand.o \
	src/backends/generic/platdev.o \
	src/backends/generic/socglue.o \
	src/backends/generic/devicetree.o

kdal-$(CONFIG_KDAL_QEMU_BACKEND) += \
	src/backends/qemu/qemubackend.o \
	src/backends/qemu/virtioio.o \
	src/backends/qemu/virtioaccel.o \
	src/backends/qemu/mmio.o

kdal-$(CONFIG_KDAL_EXAMPLE_DRIVERS) += \
	src/drivers/example/uartdriver.o \
	src/drivers/example/i2cdriver.o \
	src/drivers/example/spidriver.o \
	src/drivers/example/gpudriver.o

# KUnit suites, built into kdal.ko so they can call its internal API (KDAL
# exports no symbols). Needs a kernel with CONFIG_KUNIT=y; the suites run
# when the module loads and report in KTAP on the kernel log:
#   make KDAL_KUNIT=y
kdal-$(KDAL_KUNIT) += \
	tests/kunit/test_registry.o \
	tests/kunit/test_event.o \
	tests/kunit/test_core.o \
	tests/kunit/test_driver.o \
	tests/kunit/test_demand.o
# the accelerator suite tests the GPU example driver
ifeq ($(CONFIG_KDAL_EXAMPLE_DRIVERS),y)
kdal-$(KDAL_KUNIT) += tests/kunit/test_accel.o
endif

# $(src), not $(PWD): before Linux 6.13 Kbuild reads this file again from
# the kernel's directory, where $(PWD) is the kernel tree (KD-01).
ccflags-y += -I$(src)/include
