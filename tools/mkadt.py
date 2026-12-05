#!/usr/bin/env python3
"""Build the minimal Apple Device Tree that the SWEET xnu needs to boot.

Only what the early boot path actually reads (see NOTES.md); every MMIO
address comes from the sweet live FDT. Usage:
    mkadt.py OUT.adt [--board sweet|alioth] [--dump] [--qemu] [--highmem]
               [--box [DEST=]SRC ...]

--box packs a file (destination defaults to its basename) into the
/sweet-box node, which sweet_box.c installs at boot with sweetboxroot=1:
one "file<N>" property per entry, value = u16 destlen | dest | u32 size |
data, plus "count" (and "version"=1).
"""
import hashlib, os, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import adt  # noqa: E402

# Kernel-managed RAM: above every Qualcomm XPU carve-out (see NOTES.md)
PHYS_BASE = 0xb0000000
MEM_SIZE = 0x4d000000
# Panic log buffer, carved from the TOP of the dram range and exposed to XNU as
# /pram + /chosen/embedded-panic-log-size. Without it, pe_init.c's
# check_for_panic_log() leaves gPanicBase == 0, debug_log_init() bails out twice
# and the kernel hangs right after "kdp_core zlib memory" — reproduced on QEMU
# and independently on ios-fajita.
PANIC_LOG_SIZE = 0x100000
# --highmem (phone only): the whole upper DDR bank. The live FDT memory node is
# <0x80000000 2G>, <0x1_00000000 0xfcc00000>; every fixed reserved-memory
# carve-out is in the low bank and the dynamic pools are limited below 4G.
HIGH_PHYS_BASE = 0x100000000
HIGH_MEM_SIZE = 0xfcc00000
# /arm-io children are relative to this; it must not be 0 (serial_init bails)
SOC_BASE = 0x01000000

GICD, GICD_SIZE = 0x17a00000, 0x10000
GICR, GICR_SIZE = 0x17a60000, 0x100000
FB, FB_SIZE = 0x9c000000, 0x1700000
SWEET_ECID = 0x5357454554000001  # 'SWEET' + 1, synthetic
FB_W, FB_H, FB_STRIDE = 1080, 2400, 1080 * 4
# Internal UFS host (ufshc@1d84000 "ufs_mem"); QEMU virt has none
UFS, UFS_SIZE = 0x01d84000, 0x3000
TIMEBASE = 19200000
VTIMER_INTID = 19
# QEMU virt (-M virt,gic-version=3 -cpu cortex-a76): GICD/GICR and the generic timer's CNTFRQ
QEMU_GICD, QEMU_GICR, QEMU_TIMEBASE = 0x08000000, 0x080a0000, 62500000
QEMU_VTIMER_INTID = 27

# ---- per-board constants ----
# GICD/GICR/UFS/FB/TIMEBASE are identical on sweet (SM7150) and alioth (SM8250):
# both use the kona-family layout at 0x17a00000/0x17a60000/0x01d84000/0x9c000000.
# What differs: DRAM layout, the architected timer's virtual PPI (sweet DT wires
# CNTV to PPI 3 = INTID 19; alioth to PPI 11 = INTID 27, the standard
# position), and the CPU (kryo470 vs kryo480 tri-cluster). The panel does NOT
# differ: alioth's active panel (cmdline msm_drm.dsi_display0 =
# qcom,mdss_dsi_k11a_38_08_0a_dsc_cmd, node at live.dts:24074) is 1080x2400
# @4320, the same as sweet - an earlier extraction read a non-active 1440x2880
# timing node (first panel-width hit) and that wrong value made the kernel's
# ADT-driven fbcon shear text (stage-2 scramble, 2026-10-22). Verified against
# the shim rendering at stride 4320 on the phone.
# FREQS is a list of (lowest_core_in_cluster, clock_frequency) breakpoints ordered
# highest-cluster first; a core takes the frequency of the first breakpoint whose
# core index is <= it.
BOARDS = {
    # sweet = Redmi Note 10 Pro, SM7150, 6x A55 + 2x A76.
    'sweet': dict(
        PHYS_BASE=0xb0000000, MEM_SIZE=0x4d000000,
        HIGH_PHYS_BASE=0x100000000, HIGH_MEM_SIZE=0xfcc00000,
        GICD=0x17a00000, GICR=0x17a60000,
        FB=0x9c000000, FB_SIZE=0x1700000,
        FB_W=1080, FB_H=2400, FB_STRIDE=1080 * 4,
        ECID=0x5357454554000001,  # 'SWEET'+1, synthetic
        UFS=0x01d84000, UFS_SIZE=0x3000,
        TIMEBASE=19200000, VTIMER_INTID=19,
        COMPAT=('D22AP', 'iPhone10,3', 'xiaomi,sweet', 'qcom,sm7150', 'AppleARM'),
        CPU_COMPAT=('qcom,kryo470', 'ARM,v8'),
        FREQS=((6, 2304000000), (0, 1804800000)),
    ),
    # alioth = Xiaomi Mi 11X, SM8250-AC (kona), 4x A55 + 3x A77 + 1x A77 prime.
    # RAM: low bank 0x80000000..0xbbb00000 with a carve-out at 0xb0400000
    # (disp_rdump, +0x1000000); low kernel window starts above it. Upper bank
    # is contiguous 0x1_00000000..0x2_80000000 (6 GB) with no fixed carve-outs
    # above 4G (verify at boot). 'xiaomi,sweet' is kept in root compatible so
    # SweetPlatformExpert (IONameMatch='xiaomi,sweet') still matches; drivers
    # test for 'xiaomi,alioth' to select board-specific paths.
    'alioth': dict(
        PHYS_BASE=0xb4000000, MEM_SIZE=0x7000000,
        HIGH_PHYS_BASE=0x100000000, HIGH_MEM_SIZE=0x140000000,
        GICD=0x17a00000, GICR=0x17a60000,
        FB=0x9c000000, FB_SIZE=0x1700000,
        FB_W=1080, FB_H=2400, FB_STRIDE=1080 * 4,
        ECID=0x414c494f54480001,  # 'ALIOTH'+1, synthetic
        UFS=0x01d84000, UFS_SIZE=0x3000,
        TIMEBASE=19200000, VTIMER_INTID=27,
        COMPAT=('D22AP', 'iPhone10,3', 'xiaomi,alioth', 'xiaomi,sweet',
                'qcom,sm8250', 'AppleARM'),
        # SweetCPU matches its IOKit personality on 'qcom,kryo470' (the only
        # kernel consumer of the cpu compatible); keep the same match key as
        # sweet or the CPU nubs never match and ml_wait_max_cpus() hangs.
        CPU_COMPAT=('qcom,kryo470', 'ARM,v8'),
        FREQS=((7, 2841600000), (4, 2419200000), (0, 1804800000)),
    ),
}


def cpu_freq(b, core):
    """Clock frequency (Hz) for a logical core from the board's FREQS table.

    FREQS is ordered highest-cluster first; the first breakpoint whose core
    index is <= core identifies that core's cluster."""
    for first, f in b['FREQS']:
        if core >= first:
            return f
    return b['FREQS'][-1][1]


BOOT_MANIFEST_HASH = hashlib.sha384(b'sweet boot manifest').digest()

# The iOS userland is the iPhone X (iPhone10,3 / D22AP) IPSW. MobileGestalt
# derives product type, device class, home-button-less UI, artwork etc. from
# the root identity and /product of the real D22AP device tree. That tree is
# an Apple artifact (kept out of git): extract it from the IPSW with
#   tools/remotezip.py URL DeviceTree.d22ap.im4p DIR
#   ipsw img4 im4p extract DIR/Firmware/all_flash/DeviceTree.d22ap.im4p -o d22ap.adt
D22AP_ADT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '../research/ipsw-x/d22ap.adt')


def d22ap_product(path=D22AP_ADT):
    """/product properties of the real D22AP tree, without the syscfg
    placeholders iBoot would fill in (flag bit set) and the node bookkeeping."""
    if not os.path.exists(path):
        print(f'warning: {path} missing, no /product node', file=sys.stderr)
        return None
    root, _ = adt.parse(open(path, 'rb').read())
    for c in root.children:
        if dict((k, v) for k, f, v in c.props).get('name') == b'product\0':
            return [(k, v) for k, f, v in c.props if not f and k not in ('name', 'AAPL,phandle')]
    raise SystemExit(f'{path}: no /product node')

u32 = lambda *v: struct.pack('<%dI' % len(v), *v)
u64 = lambda *v: struct.pack('<%dQ' % len(v), *v)
cstr = lambda s: s.encode() + b'\0'


def node(name, props=(), children=()):
    n = adt.Node()
    n.props = [('name', 0, cstr(name))] + [(k, 0, v) for k, v in props]
    n.children = list(children)
    return n


def build(seed=None, qemu=False, highmem=False, board='sweet', gpu_props=(),
          box_props=()):
    """qemu=True: same tree, but with QEMU virt's GIC addresses and CNTFRQ (tools/qemu-sweet.py)."""
    b = BOARDS[board]
    PHYS_BASE, MEM_SIZE = b['PHYS_BASE'], b['MEM_SIZE']
    HIGH_PHYS_BASE, HIGH_MEM_SIZE = b['HIGH_PHYS_BASE'], b['HIGH_MEM_SIZE']
    GICD, GICR = b['GICD'], b['GICR']
    FB, FB_SIZE, FB_W, FB_H, FB_STRIDE = (
        b['FB'], b['FB_SIZE'], b['FB_W'], b['FB_H'], b['FB_STRIDE'])
    SWEET_ECID = b['ECID']
    UFS, UFS_SIZE = b['UFS'], b['UFS_SIZE']
    TIMEBASE, VTIMER_INTID = b['TIMEBASE'], b['VTIMER_INTID']
    COMPAT = b['COMPAT']
    CPU_COMPAT = b['CPU_COMPAT']

    phys_base, mem_size = (HIGH_PHYS_BASE, HIGH_MEM_SIZE) if highmem else (PHYS_BASE, MEM_SIZE)
    # Carve the panic log off the top so the kernel never allocates over it.
    panic_base = phys_base + mem_size - PANIC_LOG_SIZE
    mem_size -= PANIC_LOG_SIZE
    gicd, gicr, timebase = (QEMU_GICD, QEMU_GICR, QEMU_TIMEBASE) if qemu else (GICD, GICR, TIMEBASE)
    seed = seed if seed is not None else os.urandom(64)
    phandle = iter(range(1, 1000))
    ph = lambda: ('AAPL,phandle', u32(next(phandle)))

    chosen = node('chosen', [
        ph(),
        # xiongnemo/hakios-alioth's board driver asks /chosen for this and
        # compares exactly 7 bytes with "alioth" (bsd/dev/hakios.board.c
        # hakios_board_is_alioth(): size == 7 && memcmp(..., "alioth", 7)).
        # Seven bytes means the terminating NUL is included, so cstr() is
        # required. It selects the K40's 370/470/570/670 MHz GPU table and
        # the 2400-line panel instead of the UMI defaults.
        *([('hakios-board', cstr('alioth'))] if board == 'alioth' else []),
        ('dram-base', u64(phys_base)),
        ('dram-size', u64(mem_size)),
        ('random-seed', seed),
        ('debug-enabled', u32(1)),
        ('embedded-panic-log-size', u32(PANIC_LOG_SIZE)),
        ('firmware-version', cstr('sweet-shim')),
        ('system-firmware-version', cstr('sweet-shim')),
        # iBoot's SHA-384 of the boot manifest; /sbin/mount -P 1 exits unless
        # it exists (bind mounts /private/preboot/<hex>/usr/standalone/firmware,
        # tolerating a missing directory). Fixed stand-in value.
        ('boot-manifest-hash', BOOT_MANIFEST_HASH),
        # libimg4 (cryptexd) aborts "failed to get crypto algorithm" without
        # it; real A11+ device trees say sha2-384.
        ('crypto-hash-method', cstr('sha2-384')),
        # MobileGestalt's screen class: display-scale (u32, default 0) comes
        # from /chosen, the pixel size from IOMobileFramebuffer. Scale 0 makes
        # SpringBoard's FBSDisplayMode "infxinf@0x" invalid. 1080x2400 @3x =
        # 360x800 points (like iPhone X class devices).
        ('display-scale', u32(3)),
        # XNU derives IOPlatformUUID (gethostuuid) from these on arm; without
        # them CFPreferences cannot use kCFPreferencesCurrentHost (no ByHost
        # files), so e.g. DataMigration never records LastSystemVersion and
        # migrates on every boot. Synthetic ECID (not the phone's); chip-id
        # of the A11 that the iPhone X userland expects.
        ('unique-chip-id', struct.pack('<Q', SWEET_ECID)),
        ('chip-id', u32(0x8015)),
        # Security status as on a dev-fused, undemoted board (tuple 0,0,1,1):
        # MobileGestalt reads these from /chosen, and mobileactivationd's
        # DeviceType then takes its native "Hactivation" branch (state
        # Activated without an activation record; no SEP, no baseband here).
        ('certificate-production-status', u32(0)),
        ('effective-production-status-ap', u32(0)),
        ('certificate-security-mode', u32(1)),
        ('effective-security-mode-sep', u32(1)),
    ], [node('memory-map', [ph()]),
        # Local boot policy (kern_csr.c): SIP relaxed like `csrutil disable`
        # (lp-sip0: untrusted kexts, unrestricted FS, task_for_pid, kernel
        # debugger, dtrace, nvram), lp-sip1: unauthenticated (unsealed) root.
        # The iOS shared cache is in no trust cache, so dyld can only map it
        # with CSR_ALLOW_UNRESTRICTED_FS (vm_unix.c shared region checks).
        node('asmb', [ph(), ('lp-sip0', u64(0x6f)), ('lp-sip1', u32(1))])])

    # SWEET SMP: all eight cores in physical-core order (0-5 Cortex-A55,
    # 6-7 Cortex-A76), one homogeneous cluster. The kernel defaults to one
    # and uses cpus=N to select an initial prefix (N <= 8).
    # QEMU retains its original single-CPU tree: its MPIDRs differ from sweet.
    cpu_nodes = []
    for core in range(1 if qemu else 8):
        cpu_nodes.append(node(f'cpu{core}', [
            ph(),
            ('device_type', cstr('cpu')),
            ('compatible', cstr(CPU_COMPAT[0]) + cstr(CPU_COMPAT[1])),
            ('reg', u32(core << 8)),  # actual MPIDR Aff1:Aff0, NOT logical ID
            ('cpu-id', u32(core)),   # descriptive: XNU assigns IDs by DT order
            ('cluster-id', u32(0)),  # descriptive; see ml_parse_cpu_topology
            ('cluster-type', u32(0)),  # homogeneous CLUSTER_TYPE_SMP, not AMP
            ('die-cluster-id', u32(0)),
            ('cluster-core-id', u32(core)),
            ('l2-cache-id', u32(core)),  # distinct per-core L2 nodes in live FDT
            ('l3-cache-id', u32(0)),     # shared L3
            ('state', cstr('running' if core == 0 else 'stopped')),
            ('timebase-frequency', u32(timebase)),
            ('clock-frequency', u32(cpu_freq(b, core))),
            ('bus-frequency', u32(100000000)),
            ('memory-frequency', u32(1866000000)),
            ('peripheral-frequency', u32(timebase)),
            ('fixed-frequency', u32(timebase)),
        ]))
    cpus = node('cpus', [ph(), ('#address-cells', u32(1)),
                         ('#size-cells', u32(0))], cpu_nodes)

    gic = node('gic', [
        ph(),
        ('compatible', cstr('arm,gic-v3')),
        ('interrupt-controller', b''),
        ('virtual-timer-intid', u32(QEMU_VTIMER_INTID if qemu else VTIMER_INTID)),
        ('reg', u64(gicd - SOC_BASE, GICD_SIZE, gicr - SOC_BASE, GICR_SIZE)),
    ])
    arm_io = node('arm-io', [
        ph(),
        ('device_type', cstr('sweet-io')),
        ('compatible', cstr('sweet-io') + cstr('arm-io')),
        ('#address-cells', u32(2)),
        ('#size-cells', u32(2)),
        ('ranges', u64(0, SOC_BASE, 0x100000000 - SOC_BASE)),
    ], [gic,
        # No hardware: watchdogd checks IODeviceTree:/arm-io/wdt for no-pmu and
        # otherwise crashes trying to set the PMU boot stage (customer builds
        # ignore the -wdt_no_pmu boot-arg).
        node('wdt', [ph(), ('no-pmu', u32(1))]),
        # Main display: IOMobileFramebuffer.framework counts /arm-io children
        # with this device_type and reads the canvas size from the node
        # (the presented iPhone X size, see SweetFramebuffer.cpp);
        # the kernel's AppleCLCD matches the compatible string.
        node('disp0', [
            ph(),
            ('device_type', cstr('display-subsystem')),
            ('compatible', cstr('sweet,display')),
            ('canvas-width', u32(1125)),
            ('canvas-height', u32(2436)),
        ])])

    fbcon = node('sweet-fbcon', [
        ph(),
        ('reg', u64(FB, FB_SIZE)),
        ('width', u32(FB_W)),
        ('height', u32(FB_H)),
        ('stride', u32(FB_STRIDE)),
    ])

    # bsd/dev/sweet_ufs.c: the UFS host ABL leaves running (absolute physical reg).
    ufs = node('sweet-ufs', [
        ph(),
        ('compatible', cstr('qcom,ufshc')),
        ('reg', u64(UFS, UFS_SIZE)),
    ])

    # pmap_compute_max_asids requires the node even when no overrides are set.
    # An absent pmap-max-asids property selects XNU's own MAX_ASIDS default.
    # No effaceable storage: keybagd then reads /private/var/keybags/systembag.kb
    # as a plain plist instead of decrypting it with the effaceable key.
    defaults = node('defaults', [ph(), ('no-effaceable-storage', u32(1))])

    # MobileGestalt HomeButtonType = IODeviceTree:/buttons home-button-type
    # (D22AP: 2, no Home button; absent = 0 = Home-button device).
    buttons = node('buttons', [
        ph(),
        ('button-names', cstr('volup') + cstr('voldown') + cstr('hold')),
        ('home-button-type', u32(2)),
        ('opposed-power-vol-buttons', u32(1)),
    ])

    product_props = d22ap_product()
    product = [node('product', [ph()] + product_props)] if product_props else []

    # Panic log region. /pram reg = <phys size>; it sits just above the
    # dram-size we expose, so XNU maps it but never allocates into it.
    pram = node('pram', [ph(), ('reg', u64(panic_base) + u64(PANIC_LOG_SIZE))])

    # Identity of the iPhone X whose userland runs here: compatible[0] is
    # hw.model/hw.target (D22AP), model is hw.machine/hw.product
    # (iPhone10,3). 'xiaomi,sweet' stays for SweetPlatformExpert matching.
    # GPU firmware for bsd/dev/sweet_gpu.c: trust-zone-visible blobs live in
    # the ADT as raw properties (SecureDTLookupEntry("/sweet-gpu")).
    gpu = [node('sweet-gpu', [ph()] + list(gpu_props))] if gpu_props else []
    # SWEETBOX root install from the boot image (bsd/dev/sweet_box.c):
    # /sweet-box has "version", "count" and one "file<N>" property per file,
    # value = u16 destlen | dest (relative, no leading '/') | u32 size | data.
    box = [node('sweet-box', [ph(), ('version', u32(1)),
                              ('count', u32(len(box_props)))] + list(box_props))
           ] if box_props else []

    return node('device-tree', [
        ph(),
        ('compatible', b''.join(cstr(s) for s in COMPAT)),
        ('model', cstr('iPhone10,3')),
        ('target-type', cstr('D22')),
        ('target-sub-type', cstr('D22AP')),
        ('manufacturer', cstr('Apple Inc.')),
        ('#address-cells', u32(2)),
        ('#size-cells', u32(2)),
    ], [chosen, defaults, cpus, arm_io, fbcon, buttons, pram] + product + gpu + box + ([] if qemu else [ufs]))


if __name__ == '__main__':
    board = 'sweet'
    if '--board' in sys.argv:
        board = sys.argv[sys.argv.index('--board') + 1]
        if board not in BOARDS:
            raise SystemExit(f'unknown board {board!r}; have {", ".join(BOARDS)}')
    # GPU firmware blobs (Adreno 650): --gmu-fw, --sqe-fw, --zap-mdt, --zap-seg.
    gpu_props = []
    for opt, prop in (('--gmu-fw', 'gmu-firmware'), ('--sqe-fw', 'sqe-firmware'),
                      ('--zap-mdt', 'zap-metadata'), ('--zap-seg', 'zap-segment')):
        if opt in sys.argv:
            data = open(sys.argv[sys.argv.index(opt) + 1], 'rb').read()
            print(f'{opt}: {len(data)} bytes -> /sweet-gpu {prop}', file=sys.stderr)
            gpu_props.append((prop, data))
    # SWEETBOX root install payloads: --box [DEST=]SRC, repeatable.
    box_props = []
    for i, arg in enumerate(sys.argv):
        if arg != '--box' or i + 1 >= len(sys.argv):
            continue
        spec = sys.argv[i + 1]
        dest, src = spec.split('=', 1) if '=' in spec else (os.path.basename(spec), spec)
        dest = dest.lstrip('/')
        if not dest or len(dest) > 255 or '\0' in dest:
            raise SystemExit(f'--box: bad destination {dest!r}')
        data = open(src, 'rb').read()
        packed = struct.pack('<H', len(dest)) + dest.encode() + struct.pack('<I', len(data)) + data
        box_props.append((f'file{len(box_props)}', packed))
        print(f'--box: {len(data)} bytes -> /sweet-box /{dest}', file=sys.stderr)
    root = build(qemu='--qemu' in sys.argv, highmem='--highmem' in sys.argv, board=board,
                 gpu_props=gpu_props, box_props=box_props)
    blob = adt.serialize(root)
    open(sys.argv[1], 'wb').write(blob)
    if '--dump' in sys.argv:
        adt.dump(adt.parse(blob)[0])
    print(f'{sys.argv[1]}: {len(blob)} bytes (board={board})', file=sys.stderr)
