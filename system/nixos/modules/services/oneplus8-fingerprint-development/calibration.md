# Offline fingerprint calibration rehearsal

Use an isolated, offline scratch space with no phone or live state mounted. Keep the
factory pair and the trusted export manifest private, outside Git and the Nix
store. Supply the intended handset's unique hostname independently. This checks
consistency with the trusted manifest. It cannot establish provenance if someone
can replace the manifest too.

The UTF-8 JSON manifest has a 4096-byte limit. Replace the digest placeholders
with the 64 lowercase hexadecimal digits recorded at export.

```json
{
  "format": 1,
  "owner": "test-phone",
  "files": {
    "gf_persist_unlock.so": {"size": 296976, "sha256": "<persist digest>"},
    "gf_preprocess_unlock.so": {"size": 68, "sha256": "<preprocess digest>"}
  }
}
```

Use absolute paths without symlinks or `..`. Each input must be a single-link
regular file owned by the caller with no group or other permissions. Pass
persist first and preprocess second. Verification alone creates no files.

```sh
python3 -IB calibration.py --check-for test-phone --manifest /inputs/manifest.json \
  /inputs/persist.bin /inputs/preprocess.bin
```

For a rehearsal append `--output /tmp/private/rehearsal`. The parent must
already belong to the caller with mode 0700. The output must be absent.
After verifying both files the tool writes only their verified bytes under
`state/mnt/vendor/persist/data/` within the new directory, with directories
mode 0700 and files mode 0600. Discard the scratch space after testing,
including any partial output from an I/O failure. The tool does no live
installation, provisioning, enrollment or authentication.

Run `python3 -IB test_calibration.py` for the synthetic CLI tests.
