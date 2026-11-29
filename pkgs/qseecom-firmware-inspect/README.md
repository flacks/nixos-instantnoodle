# QSEECom firmware inspection

Offline tooling for the AArch64 split-firmware profile found in the OnePlus 8
Goodix applications. No firmware is included, loaded, or executed. No device,
secure storage, fingerprint template, or GPIO is accessed. Structural validation
and SHA-256 hashes do **not** authenticate the Qualcomm signature.

```
qseecom-firmware-inspect /path/to/existing/firmware gfp9638
```

The default command reports the input hashes, program headers, and two distinct
representations without writing either one:

* **Packed QSEECom input:** the complete MDT, then b00 through bNN in program
  header order, including NULL and DYNAMIC segments. No ELF offset padding.
* **Analysis ELF:** numbered segments placed at their ELF `p_offset`, with gaps
  filled by zeros. Overlaps must contain identical bytes. This is for static
  analysis only and is **not** the QSEECom load buffer.

Optional `--analysis-elf PATH` and `--packed-image PATH` write new files and
refuse existing destinations. Use RAM scratch for disposable analysis files.
This initial profile requires an ELF64 little-endian AArch64 ET_DYN image, with
MDT equal to the b00 header plus b01 hash/certificate segment. Other packaging
formats are rejected. Keep every segment from the same firmware version.

Protocol references:

* OnePlus SM8250 stock kernel, commit
  `cad09e061ef6cf689a4a1e54d27562e0f042236a`,
  `drivers/misc/qseecom.c`: `__qseecom_get_fw_data`,
  `__qseecom_load_fw`, `qseecom_load_app`.
* Stock `libQSEEComAPI.so`, SHA-256
  `f5274283690c77730166d928ba55507d171e8c6f40af6195ce2500f43423e27c`,
  `__QSEECom_load_image` at ELF offset `0x561c`: corroborates file order and
  total length for that OTA version. This is not the test handset's installed library hash.

The kernel SCM layer currently exports app lookup/send but no app load/unload
interface. A live loader needs serialized completion, callback handling, and
proven shared-memory lifetime; this host tool does not supply that transport.
Loading also runs trusted-application startup code, which requires its own
storage-side-effect review before a live experiment.
