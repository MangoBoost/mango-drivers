# SPDX-License-Identifier: GPL-2.0
#
# libcompat — kernel-compat feature probes shared by the mango modules.
#
# Every flag here is a *semantic* feature test derived from the target
# kernel's own headers (grep/sed content probes), never from
# LINUX_VERSION_CODE: distro kernels backport APIs, so version gating
# misidentifies leaves (RHEL/Rocky/Ubuntu HWE).  Every probe must carry
# its own documentation: which kernel release changed the API and which
# distro kernels are known to backport it (see README.md).
#
# Probe style: always match the DECLARATION FORM (member `(*name)(`,
# call form `name(`, or a typed prefix) — never a bare token.  Bare
# tokens false-positive on comments/backport residue in distro headers.
#
# Header-content probes need the kernel *source* tree.  Yocto/PetaLinux
# passes KERNEL_PATH (separate from KERNEL_BUILD); plain builds set only
# KERNEL_BUILD, which also holds the headers.
KERNEL_PATH ?= $(KERNEL_BUILD)

# Split kernel-headers: $(KERNEL_BUILD) holds only the flavour-specific tree,
# the shared include/ lives elsewhere.  Debian names it in a stub Makefile
# (`include /usr/src/linux-headers-<abi>-common/Makefile`); Ubuntu symlinks
# include/ into the flavour dir, so there this stays empty.  The sibling scan
# covers layouts that do neither.
_KBUILD_SRCTREE := $(shell sed -n 's,^include \(.*\)/Makefile$$,\1,p' \
	$(KERNEL_BUILD)/Makefile 2>/dev/null | head -1)
_KBUILD_COMMON := $(strip $(if $(wildcard $(_KBUILD_SRCTREE)/include),$(_KBUILD_SRCTREE),\
	$(shell d=$$(readlink -f $(KERNEL_BUILD) 2>/dev/null); \
		while [ "$$d" != "$${d%-*}" ]; do \
			d=$${d%-*}; \
			for c in "$$d-common" "$$d"; do \
				[ -d "$$c/include" ] && { echo "$$c"; exit 0; }; \
			done; \
		done)))

# $(call compat-hdr,<relative-path>) -> first existing candidate
compat-hdr = $(firstword $(wildcard $(KERNEL_PATH)/include/$(1) $(KERNEL_BUILD)/include/$(1) $(_KBUILD_COMMON)/include/$(1) $(KERNEL_BUILD)/source/include/$(1)))

MANGO_FLAGS += -I$(TOPLEVEL)/libcompat/include

# Some Ubuntu kernel-headers packages ship a modpost that includes these
# headers without shipping them; empty stubs fill in only when one is missing.
ifeq ($(and $(call compat-hdr,linux/elfnote-lto.h),$(call compat-hdr,linux/export-internal.h)),)
override KCFLAGS += -isystem $(TOPLEVEL)/libcompat/kheaders
endif

# Literal parens for probe patterns: make cannot carry unbalanced ( or )
# inside conditionals/function calls, so patterns reference these instead.
lp := (
rp := )

# $(call compat-member-has,<member>,<needle>,<header>) -> y/empty
# Captures the ops-member declaration `(*<member>)(...);` up to its
# terminating ';' (they span lines) and tests it for <needle>.
compat-member-has = $(shell sed -n '/$(lp)\*$(1)$(rp)$(lp)/,/;/p' $(3) 2>/dev/null | grep -Fq '$(2)' && echo y)

# $(call compat-decl-has,<decl-prefix>,<needle>,<header>) -> y/empty
# Same, for a top-level declaration starting with `<decl-prefix>(`.
compat-decl-has = $(shell sed -n '/$(1)$(lp)/,/;/p' $(3) 2>/dev/null | grep -Fq '$(2)' && echo y)

COMPAT_NETDEV_H  := $(call compat-hdr,linux/netdevice.h)
COMPAT_EVENTFD_H  := $(call compat-hdr,linux/eventfd.h)
COMPAT_PLATFORM_H := $(call compat-hdr,linux/platform_device.h)
COMPAT_CLASS_H    := $(call compat-hdr,linux/device/class.h)
COMPAT_PCI_H      := $(call compat-hdr,linux/pci.h)
COMPAT_SYSFS_H    := $(call compat-hdr,linux/sysfs.h)
COMPAT_DEVICE_H   := $(call compat-hdr,linux/device.h)
COMPAT_DELAY_H    := $(call compat-hdr,linux/delay.h)
COMPAT_PM_H       := $(call compat-hdr,linux/pm.h)
COMPAT_DEVLINK_H  := $(call compat-hdr,net/devlink.h)
COMPAT_UAPI_ETHTOOL_H := $(call compat-hdr,uapi/linux/ethtool.h)
COMPAT_VIRTIO_CONFIG_H := $(call compat-hdr,linux/virtio_config.h)
COMPAT_SOCKET_H   := $(call compat-hdr,linux/socket.h)
COMPAT_SVC_H      := $(call compat-hdr,linux/sunrpc/svc.h)
COMPAT_SVCSOCK_H  := $(call compat-hdr,linux/sunrpc/svcsock.h)
COMPAT_SVC_XPRT_H := $(call compat-hdr,linux/sunrpc/svc_xprt.h)
COMPAT_SYMVERS    := $(firstword $(wildcard $(KERNEL_BUILD)/Module.symvers $(_KBUILD_COMMON)/Module.symvers))

# --- eventfd ----------------------------------------------------------
# eventfd_signal() lost its counter arg in v6.8 (RHEL 9.5).
ifneq ($(shell grep -Fqs 'eventfd_signal$(lp)struct eventfd_ctx *ctx$(rp)' $(COMPAT_EVENTFD_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_EVENTFD_SIGNAL_NO_COUNTER
endif

# --- platform ---------------------------------------------------------
# platform_driver::remove returns void from v6.11.
ifneq ($(shell grep -Fqs 'void $(lp)*remove$(rp)$(lp)struct platform_device' $(COMPAT_PLATFORM_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_PLATFORM_REMOVE_RETURNS_VOID
endif

# --- driver core ------------------------------------------------------
# class_create() lost its module arg in v6.4 (RHEL 9's 5.14 has the new form).
ifneq ($(shell grep -Fqs 'class_create$(lp)const char' $(COMPAT_CLASS_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_CLASS_CREATE_NO_MODULE
endif

# bin_attribute::read takes const struct bin_attribute * from v6.13 (the
# constification of sysfs attribute ops). Ubuntu jammy and RHEL 9 carry the
# older mutable form.
ifeq ($(call compat-member-has,read,const struct bin_attribute,$(COMPAT_SYSFS_H)),y)
MANGO_FLAGS += -DMANGO_COMPAT_BIN_ATTR_READ_CONST
endif

# attribute_group::bin_attrs holds const struct bin_attribute *const * from
# v6.16 (the same constification; v6.14-6.15 keep the mutable form beside a
# bin_attrs_new). Ubuntu jammy and RHEL 9 carry the mutable form.
ifneq ($(shell grep -Eqs 'const struct bin_attribute[[:space:]]+\*const \*bin_attrs;' $(COMPAT_SYSFS_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_GROUP_BIN_ATTRS_CONST
endif

# class::devnode takes const struct device * from v6.2 (RHEL 9 backport).
ifneq ($(shell grep -Fqs 'devnode$(rp)$(lp)const struct device' $(COMPAT_CLASS_H) $(COMPAT_DEVICE_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_CLASS_DEVNODE_CONST_DEV
endif

# --- pci --------------------------------------------------------------
# struct pci_dev gained pcie_cap_lock in upstream 5e70d0acf082 (2023, "PCI: Add
# locking to RMW PCI Express Capability Register accessors"); it serializes
# read-modify-write of Link Control. Backported to stable v6.1.y and to SUSE
# SLE12-SP5, so probe the member, not a version. Absent on Ubuntu 5.15.0-164,
# present on 6.8.
ifneq ($(shell grep -Eqs '^[[:space:]]*spinlock_t[[:space:]]+pcie_cap_lock;' $(COMPAT_PCI_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_HAS_PCIE_CAP_LOCK
endif

# --- power management -------------------------------------------------
# DEFINE_SIMPLE_DEV_PM_OPS() replaced SIMPLE_DEV_PM_OPS() in v5.17.
ifneq ($(shell grep -Fqs 'define DEFINE_SIMPLE_DEV_PM_OPS$(lp)' $(COMPAT_PM_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_HAS_DEFINE_SIMPLE_DEV_PM_OPS
endif

# pm_sleep_ptr() added in v5.17.
ifneq ($(shell grep -Fqs 'define pm_sleep_ptr$(lp)' $(COMPAT_PM_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_HAS_PM_SLEEP_PTR
endif

# --- timers -----------------------------------------------------------
# usleep_range_state() added in v5.16 (Ubuntu 22.04 5.15.0-191 and RHEL 9.8
# 5.14.0-687 carry it); the idle sleep's one name across kernels.
ifneq ($(shell grep -Fqs 'void usleep_range_state$(lp)unsigned long' $(COMPAT_DELAY_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_HAS_USLEEP_RANGE_STATE
endif

# --- netdev -----------------------------------------------------------
# The plain netif_napi_add() only lost its weight arg in v6.1 (v5.19/v6.0
# have _weight AND the 4-arg plain form) — probe the 3-arg form itself:
# capture the prototype up to its opening brace and test for 'weight'.
ifeq ($(shell sed -n '/netif_napi_add$(lp)struct net_device/,/{/p' $(COMPAT_NETDEV_H) 2>/dev/null | grep -Fq 'weight' || echo y),y)
ifneq ($(shell grep -Fqs 'netif_napi_add$(lp)struct net_device' $(COMPAT_NETDEV_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_NETIF_NAPI_ADD_NO_WEIGHT
endif
endif

# --- devlink ----------------------------------------------------------
# devlink_info_driver_name_put() was removed in v6.2; the core fills it.
ifneq ($(shell grep -Fqs 'devlink_info_driver_name_put$(lp)' $(COMPAT_DEVLINK_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_HAS_DEVLINK_DRIVER_NAME_PUT
endif

# devlink_register() became void in v5.16 (RHEL 9 has it).
ifneq ($(shell grep -Fqs 'void devlink_register$(lp)struct devlink' $(COMPAT_DEVLINK_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_DEVLINK_REGISTER_RETURNS_VOID
endif

# devlink_health_reporter_create() lost its u64 graceful_period arg in v6.18
# (d2b007374551); the value now lives in ops->default_graceful_period.
# RHEL 9.8 (5.14) and RHEL 10.2 (6.12) backport it.  Probe the ops member,
# which only exists in the new form.
ifneq ($(shell grep -Fqs 'u64 default_graceful_period;' $(COMPAT_DEVLINK_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_DEVLINK_HEALTH_GRACE_IN_OPS
endif

# --- ethtool ----------------------------------------------------------
# ETHTOOL_LINK_EXT_STATE_MODULE and its CMIS substate (v5.16).
ifneq ($(shell grep -Fqs 'ETHTOOL_LINK_EXT_STATE_MODULE,' $(COMPAT_UAPI_ETHTOOL_H) && grep -Fqs 'ETHTOOL_LINK_EXT_SUBSTATE_MODULE_CMIS_NOT_READY' $(COMPAT_UAPI_ETHTOOL_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_ETHTOOL_HAS_LINK_EXT_STATE_MODULE
endif

# --- virtio -----------------------------------------------------------
# find_vqs takes struct virtqueue_info[] from v6.11.
ifneq ($(shell grep -Fqs 'struct virtqueue_info' $(COMPAT_VIRTIO_CONFIG_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_HAS_VIRTQUEUE_INFO
endif

# --- socket -----------------------------------------------------------
# kernel_bind() takes struct sockaddr_unsized from v7.0.
ifneq ($(shell grep -Fqs 'struct sockaddr_unsized' $(COMPAT_SOCKET_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_KERNEL_BIND_TAKES_UNSIZED
endif

# --- sunrpc -----------------------------------------------------------
# The svc API changed shape many times across 5.15 - 7.0 and vendor kernels;
# each probe below keys on one declaration form (see mango_compat/sunrpc.h).
ifeq ($(call compat-decl-has,void svc_destroy,struct svc_serv **,$(COMPAT_SVC_H)),y)
MANGO_FLAGS += -DMANGO_COMPAT_SVC_DESTROY_TAKES_SVCP
endif

ifneq ($(shell grep -Fqs 'sv_refcnt' $(COMPAT_SVC_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_SVC_DESTROY_TAKES_KREF
endif

ifneq ($(shell grep -Fqs 'struct svc_serv_ops' $(COMPAT_SVC_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_SVC_CREATE_TAKES_OPS
endif

ifneq ($(shell grep -qsw 'svc_xprt_create' $(COMPAT_SYMVERS) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_HAS_SVC_XPRT_CREATE
endif

ifeq ($(call compat-decl-has,int svc_addsock,struct net,$(COMPAT_SVCSOCK_H)),y)
MANGO_FLAGS += -DMANGO_COMPAT_SVC_ADDSOCK_TAKES_NET
endif

ifneq ($(shell grep -Eqs 'void[[:space:]]+svc_recv' $(COMPAT_SVCSOCK_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_SVC_RECV_IS_VOID
endif

ifneq ($(shell grep -Eqs 'svc_recv.*long' $(COMPAT_SVCSOCK_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_SVC_RECV_TAKES_TIMEOUT
endif

ifneq ($(shell grep -qsw 'svc_process' $(COMPAT_SYMVERS) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_HAS_SVC_PROCESS
endif

ifneq ($(shell grep -Fqs 'svc_thread_should_stop' $(COMPAT_SVC_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_HAS_SVC_THREAD_SHOULD_STOP
endif

ifneq ($(shell grep -Fqs 'svc_thread_init_status' $(COMPAT_SVC_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_HAS_SVC_THREAD_INIT_STATUS
endif

ifneq ($(shell grep -Fqs 'pc_argzero' $(COMPAT_SVC_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_SVC_PROC_HAS_ARGZERO
endif

ifneq ($(shell grep -Fqs 'pc_name' $(COMPAT_SVC_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_SVC_PROC_HAS_NAME
endif

ifneq ($(shell grep -Eqs 'vs_dispatch.*__be32' $(COMPAT_SVC_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_SVC_DISPATCH_TAKES_STATP
endif

ifneq ($(shell grep -Eqs 'enum svc_auth_status.*pg_authenticate' $(COMPAT_SVC_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_PG_AUTH_RETURNS_ENUM
endif

ifneq ($(shell grep -Fqs 'pg_stats' $(COMPAT_SVC_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_SVC_PROGRAM_HAS_PG_STATS
endif

ifneq ($(shell grep -Eqs 'unsigned long.*vs_count|vs_count.*unsigned long' $(COMPAT_SVC_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_SVC_VS_COUNT_IS_LONG
endif

ifneq ($(shell grep -Eqs 'svc_set_num_threads.*unsigned int min_threads' $(COMPAT_SVC_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_SVC_SET_NUM_THREADS_TAKES_INT
endif

ifneq ($(shell grep -A1 -s 'svc_xprt_destroy_all' $(COMPAT_SVC_XPRT_H) 2>/dev/null | grep -q bool && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_SVC_XPRT_DESTROY_ALL_HAS_UNREGISTER
endif

# =====================================================================
# Probes for mango_core and mango_aux/net.  Nothing under src/mango_mgmt
# tests these flags; the headers that use them (device_link.h, timer.h,
# mm.h, interrupt.h, u64_stats.h, ethtool.h, the netdev.h and devlink.h
# additions) ship for the drivers that bind to the management driver.
# =====================================================================

COMPAT_MM_H        := $(call compat-hdr,linux/mm.h)
COMPAT_MM_TYPES_H  := $(call compat-hdr,linux/mm_types.h)
COMPAT_SCHED_MM_H  := $(call compat-hdr,linux/sched/mm.h)
COMPAT_WORKQUEUE_H := $(call compat-hdr,linux/workqueue.h)
COMPAT_TIMER_H     := $(call compat-hdr,linux/timer.h)
COMPAT_U64_STATS_H := $(call compat-hdr,linux/u64_stats_sync.h)
COMPAT_INTR_H      := $(call compat-hdr,linux/interrupt.h)
COMPAT_ETHTOOL_H   := $(call compat-hdr,linux/ethtool.h)

# --- mm ---------------------------------------------------------------
# VMA list -> maple tree (v6.1; RHEL 9.5 backported it).
ifneq ($(shell grep -Fqs 'struct maple_tree mm_mt;' $(COMPAT_MM_TYPES_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_MM_HAS_MAPLE_TREE
endif

# get_user_pages_remote(): the vmas arg was dropped in v6.5 (RHEL keeps vmas
# through 9.5).
ifeq ($(call compat-decl-has,long get_user_pages_remote,vmas,$(COMPAT_MM_H)),y)
MANGO_FLAGS += -DMANGO_COMPAT_GUP_REMOTE_TAKES_VMAS
endif

# mm_get_unmapped_area(): added v6.10 with an mm arg (RHEL 9.7); the mm
# arg was dropped again in v7.0.
ifneq ($(shell grep -Fqs 'mm_get_unmapped_area$(lp)' $(COMPAT_SCHED_MM_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_HAS_MM_GET_UNMAPPED_AREA
endif
ifneq ($(shell grep -Fqs 'mm_get_unmapped_area$(lp)struct mm_struct' $(COMPAT_SCHED_MM_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_MM_GET_UNMAPPED_AREA_TAKES_MM
endif

# --- driver core ------------------------------------------------------
# device_link_wait_removal() (v6.9, 0462c56c290a; stable backports) flushes
# the device_link_wq that link release runs on from then. Before it the
# release runs on system_long_wq.
ifneq ($(shell grep -Fqs 'void device_link_wait_removal$(lp)void$(rp)' $(COMPAT_DEVICE_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_HAS_DEVICE_LINK_WAIT_REMOVAL
endif

# __flush_workqueue() (v5.19): flush_workqueue() became a macro that warns
# when given a system workqueue.
ifneq ($(shell grep -Fqs 'void __flush_workqueue$(lp)struct workqueue_struct' $(COMPAT_WORKQUEUE_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_HAS___FLUSH_WORKQUEUE
endif

# --- timers -----------------------------------------------------------
# from_timer() renamed timer_container_of() in v6.16 (RHEL 9.8 / 10.2).
ifneq ($(shell grep -Fqs 'timer_container_of$(lp)' $(COMPAT_TIMER_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_HAS_TIMER_CONTAINER_OF
endif

# timer_delete() (v6.2+); del_timer() was removed in v6.15.
ifneq ($(shell grep -Fqs 'timer_delete$(lp)struct timer_list' $(COMPAT_TIMER_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_HAS_TIMER_DELETE
endif

# --- stats / irq ------------------------------------------------------
# u64_stats_fetch_begin_irq()/retry_irq() dropped in v6.3.
ifneq ($(shell grep -Fqs 'u64_stats_fetch_begin_irq$(lp)' $(COMPAT_U64_STATS_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_HAS_U64_STATS_FETCH_BEGIN_IRQ
endif

# irq_set_affinity_and_hint()/irq_update_affinity_hint() (v5.17) replaced
# the deprecated irq_set_affinity_hint().
ifneq ($(shell grep -Fqs 'irq_set_affinity_and_hint$(lp)' $(COMPAT_INTR_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_HAS_IRQ_SET_AFFINITY_AND_HINT
endif

# --- netdev -----------------------------------------------------------
# dev_addr_mod() (v5.17): net_device::dev_addr became const.
ifneq ($(shell grep -Fqs 'dev_addr_mod$(lp)struct net_device' $(COMPAT_NETDEV_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_HAS_DEV_ADDR_MOD
endif

# netif_napi_add_weight()/netif_napi_add_tx_weight() exist from v5.19.
ifneq ($(shell grep -Fqs 'netif_napi_add_weight$(lp)' $(COMPAT_NETDEV_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_HAS_NETIF_NAPI_ADD_WEIGHT
endif

# ndo_get_devlink_port removed in v6.2 (SET_NETDEV_DEVLINK_PORT era).
ifneq ($(shell grep -Fqs '$(lp)*ndo_get_devlink_port$(rp)$(lp)' $(COMPAT_NETDEV_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_HAS_NDO_GET_DEVLINK_PORT
endif
# ('#' would be eaten as a comment by GNU Make <= 4.2 inside $(shell))
ifneq ($(shell grep -Fqs 'define SET_NETDEV_DEVLINK_PORT' $(COMPAT_NETDEV_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_HAS_SET_NETDEV_DEVLINK_PORT
endif

# --- devlink ----------------------------------------------------------
# devl_nested_devlink_set() (v6.7, c5e1bf8a51cf) links an aux device's
# instance under its PCI function's instance.
ifneq ($(shell grep -Fqs 'int devl_nested_devlink_set$(lp)' $(COMPAT_DEVLINK_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_HAS_DEVL_NESTED_DEVLINK_SET
endif

# --- ethtool ----------------------------------------------------------
# get_rxfh takes struct ethtool_rxfh_param (v6.8; RHEL backports vary).
ifneq ($(shell grep -Fqs 'struct ethtool_rxfh_param' $(COMPAT_ETHTOOL_H) && echo y),)
MANGO_FLAGS += -DMANGO_COMPAT_GET_RXFH_TAKES_PARAM
endif
# ethtool_ops::get_link_ext_stats, link_down_events (v6.2).
ifeq ($(call compat-member-has,get_link_ext_stats,ethtool_link_ext_stats,$(COMPAT_ETHTOOL_H)),y)
MANGO_FLAGS += -DMANGO_COMPAT_ETHTOOL_HAS_LINK_EXT_STATS
endif
# get_fec_stats takes a FEC histogram (v6.18).
ifeq ($(call compat-member-has,get_fec_stats,ethtool_fec_hist,$(COMPAT_ETHTOOL_H)),y)
MANGO_FLAGS += -DMANGO_COMPAT_FEC_STATS_TAKES_HIST
endif
