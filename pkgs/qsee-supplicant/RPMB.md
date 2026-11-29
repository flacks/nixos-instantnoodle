# UFS RPMB listener

`qsee-supplicant --rpmb-device /dev/bsg/H:C:T:49476` adds listener 8192 to
the existing filesystem listeners. It is opt-in. `qsee-rpmb-check DEVICE`
performs the same device discovery and counter transport check without
registering listeners or reading or writing secure records.

The opened character device is resolved through sysfs and must identify an
enabled UFS RPMB well-known LUN, SCSI type 30, with 256-byte data blocks.
Geometry comes from that device and its controller. The backend holds an
advisory exclusive lock while open. It never programs an RPMB key; the
provisioned key and authenticated record interpretation remain in TrustZone.
The startup counter check validates the nonce, response type and result,
but does not verify the MAC.

## Qualified protocol

The installed OnePlus 8 Android B `rpmb.so` has SHA-256
`a64984030ce90da9d6fbe96d4ebd2a0b32863c25495d5ff57611261000991794`.
Its dispatcher at RVA `0x5bbc` registers a 25,600-byte buffer. This differs
from the modern [Qualcomm reference listener](https://github.com/qualcomm/minkipc/tree/d60a85d90776ecb3badeff2598974e46212d231b/listeners/librpmbservice).

| Command | Request | Response |
| --- | --- | --- |
| `0x101` | Command, version | Command, negotiated version, status, 512-byte sectors, maximum frames; version 2 adds UFS device type 9 and zero padding to 40 bytes. |
| `0x102` | Command, total output frames, request length, request offset, version | Command, status, response length, offset 20, version; response frames follow. |
| `0x103` | Read header plus authenticated batch size at offset 20 | Same response header; the final write-result frame follows. |
| `0x104` | Command, version, device ID | Command, status, partition count, offset 16. |

Header fields are little-endian u32. Stock rejects initialization version 0
with version 1, status -1 and zero geometry; it negotiates versions above 1
to version 2. The stock constants at RVAs `0x2210` and `0x2230` confirm the
empty partition response and version 0 behavior. No external partition
configuration is provided here. The Android B system base did not contain
`/system/etc/rpmb_sec_parti_cfg`; its snapshot overlay was not inspected.

RPMB frames retain the standard 512-byte layout and big-endian fields.
Reads can contain one request frame per hardware-sized batch. Writes contain
all signed frames, grouped into authenticated batches, each followed by a
result request and response. All input is checked and copied before the
overlapping response buffer is changed. Signed frame bytes are never edited.

The test handset reports 65,536 data blocks and 64 frames per hardware transfer: 32,768
sectors in the listener ABI. Buffer bounds further limit each callback.
Security Protocol Out/In uses protocol `0xec`, specific value 1, as in
[SanDisk's UFS utility](https://github.com/SanDisk-Open-Source/ufs-utils/blob/dev/scsi_bsg_util.c).

## Failure handling

Only the initial counter request may retry once after the observed power-on
Unit Attention (sense key 6, ASC `0x29`, ASCQ zero). Other transport errors,
residual bytes and malformed replies latch the backend unusable. No write is
retried after uncertain completion. Enabling RPMB also disables the daemon's
transport restart loop. An actual RPMB result error is returned unchanged and
stops later batches; a partial read reports only the frames actually received.

Tests exercise real packet-handling code with a mocked SG_IO boundary,
including multi-batch reads, preservation of signed writes, malformed input,
the startup exception and failures at every write-transfer step. Hardware
discovery and the counter exchange still require qualification on the target;
these host tests do not establish credential-store readiness or preservation.
