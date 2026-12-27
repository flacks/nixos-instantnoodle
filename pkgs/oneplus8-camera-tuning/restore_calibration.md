# Restore the rear camera calibration offline

Use a private scratch directory on an offline workstation. Keep the raw records,
the trusted manifest and the generated inputs outside public source trees.
This tool reads saved measurements only. It never accesses the phone.

Use the [Semco IMX586 focus words](../oneplus8-camera/autofocus.md) from the
original module, four bytes at 0x24 in signed little-endian macro, infinity
order. The [shading capture](README.md#further-factory-calibration) spans 1,109
bytes from 0x200 including four padding bytes. Supply each as a raw binary file.

Use a separately held record of the handset name and both original SHA-256
digests. Save the following as UTF-8 JSON, replacing both placeholders with
64 lowercase hex digits. Computing new hashes from the files being checked
cannot establish their provenance.

```json
{
  "format": 1,
  "owner": "test-phone",
  "af_sha256": "<focus bytes>",
  "lsc_sha256": "<shading bytes including padding>"
}
```

From this directory, verify the pair without writing any files.

```sh
python3 -IB restore_calibration.py --check-for test-phone \
  --manifest /private/trusted.json /private/af.bin /private/lsc.bin
```

Append a second pair of paths in the same order if independent repeat captures
exist. Both pairs must agree. Use absolute paths to distinct regular files
owned by the caller, with no group or other permissions, symlinks, hard links
or `..` components.

Append `--output /private/new` to export only after the digests, lens bounds
and software ISP profile pass. The parent directory must already belong to
the caller with mode 0700. The output directory must be absent. Discard
partial output on any failure.

For [`lib.mkPhone`](../../README.md#compose-a-configuration), import the new
`camera-calibration.nix` as `autofocus` and pass the `camera-lsc.json` path as
`shading`. Nix can place those inputs in the store. The tool does not install
them. Reacquire the measurements and update the trusted record if the camera
module changes.
