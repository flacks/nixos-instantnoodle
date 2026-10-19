# OnePlus 8 camera tuning

`imx471.yaml` supplies the stock Truly module's color correction to libcamera's
software ISP. This is an initial profile, not a complete reproduction of the
Android pipeline or a measured color-chart calibration. Lens shading, noise
reduction and exposure-dependent tuning remain separate work.

The numerical matrices were decoded from the preserved OnePlus 8 ODM file
`com.qti.tuned.truly_imx471.bin`, SHA-256
`72103ce434003cf3f3ac9b90510a81bc32cd8723775d76bbcb5d7899c19cd568`.
Parameter Parser V2's symbol 82 is the default `cc13_ipe` module. Its first AEC
region points to symbol 1057, five 72-byte `mod_cc13_cct_data` records. Each has
two padded float CCT boundaries and nine consecutive float RGB coefficients.
The IFE and BPS color tables are identity matrices. CC13Setting's hardware
packing permutes RGB to GBR; the stored table itself is row-major RGB, as
required by libcamera. The YAML preserves the constant regions and the gaps
in which the stock pipeline interpolates.

The stock sensor-module data defines a RAW10 black level of 64, equivalent to
4096 in libcamera's 16-bit tuning representation. The software ISP must include
the upstream CPU black-level ordering fix before applying these matrices.
On Chimera, metadata confirms the selected matrix, a neutral reference remains
approximately neutral, and the owner reports improved colors in Camera.

Install the file through `LIBCAMERA_IPA_CONFIG_PATH` under `simple/imx471.yaml`.
Do not apply it as a global tuning-file override: a rear sensor needs its own
profile. The configuration path is shared by WirePlumber and direct libcamera
clients, while retained audio SPA providers are unchanged.


`imx586.yaml` is the initial Semco rear profile. Its ambient-light matrix
comes from the default CC13 IFE block (symbol 53), following the first DRC,
HDR AEC, LED and AEC records to CCT symbol 2325. The default CC13 BPS block
has the identical ambient matrix; the IPE matrix is identity. The single
constant region spans 1–10,000 K. CC12 and flash-lit branches differ and are
not substituted for the selected CC13 ambient branch.

Source: preserved OnePlus 8 ODM `/lib64/camera/com.qti.tuned.semco_imx586.bin`,
SHA-256 `687e7deb2a196fee250f1b817ed0342f58f4c2fcd9a9a4473257a7b648eefc42`.
The extraction also reproduces all accepted IMX471 coefficients before
processing the rear table. Provenance and the exact branch are in the flat
`oneplus8-camera-stock-imx586-ccm.json` artifact; extraction uses
`oneplus8-camera-decode-ccm.py`. This is a stock-derived starting profile,
not a measured rear color-chart calibration. Physical color acceptance,
lens shading and autofocus remain separate checks.

## Further factory calibration

The preserved Semco sensor-module binary also describes the rear EEPROM at
7-bit address `0x54`. Its white-balance fields are four little-endian words
at offsets `0x0d`, `0x0f`, `0x11` and `0x13`, in R, Gr, Gb, B order. The
stock reader derives ratios against Gb with a Q value of 1. The five listed
illuminants all reference these same fields; they are not five independent
measurements. The per-handset green ratios measured on Chimera and Crystal
are approximately 0.996, with different red and blue ratios.

The module's lens-shading layout specifies 221 points starting at `0x200`,
with five bytes per point: four channel low bytes followed by packed two-bit
MSBs in R, Gr, Gb, B order. The stock `FormatLSCData` routine also skips one
padding byte before points 51, 102, 153 and 204. Its physical read spans
1109 bytes, rather than 1105; padding is at `0x2ff`, `0x3ff`, `0x4ff` and
`0x5ff`. Treating this region as continuous produces false discontinuities
and omits four bytes from the final point. `factory.py` follows the stock
padding rule; `test_factory.py` covers every coefficient and rejects a
truncated table.

The rule is verified in the preserved Android `camera.qcom.so`, SHA-256
`413ffb295e946da486ba2427e2fb46aeff0a9c957007c53ada761098956cef60`:
`0x709460`–`0x70948c` selects the four point indices, and `0x7092c8`–`0x709324`
advances all eight MSB/LSB offsets. The bounded read spans now match twice
on both phones; the 1105-byte prefixes match the earlier saved measurements.
Raw table values range from 221–1023 on Chimera and 221–1023 on Crystal,
with channel-specific differences. These fields are collected read-only
and are not applied to the software ISP.
Normalization, mesh geometry, the stock golden-reference relationship and
mode-dependent mapping still need qualification. Preserve calibration per
handset rather than copying one phone's EEPROM values to the other.

The flat `oneplus8-camera-factory-calibration-{chimera,crystal}.json` artifacts
retain the stock module hash, decoded layout, repeat-read check and measured
fields. `oneplus8-camera-factory-calibration.py` rejects unexpected layouts
and reads only the named WB/LSC regions. The later
`oneplus8-camera-factory-padding-qualify.py` completes the physical span and
preserves the earlier read digest. No EEPROM contents are modified.

## Stock LSC40 reference and arithmetic

`chromatix.py` extracts the observed LSC34/LSC40 hierarchy and its golden
reference from Parameter Parser V2 tuning. It checks section/symbol bounds,
record extents, CCT ranges and coefficients. Select the module identifier
explicitly when a name has multiple definitions; each of the five hierarchy
branches is also selectable. The decoder preserves unknown LSC40 trailing
fields rather than assigning unverified meanings to them.

For example, decode the preserved Semco file above with:

```sh
python3 chromatix.py /path/to/com.qti.tuned.semco_imx586.bin lsc40_ife --symbol-id 35
```

That candidate IFE module follows lens-position, DRC, HDR AEC, LED and AEC
symbols 2237–2241. Its first AEC branch uses CCT symbol 2242, with ambient
gain regions 2400–3000 K, 3400–4200 K and 4800–10000 K. The other AEC branch
uses a unity mesh at symbol 2243. Golden symbol 2244 spans 1–10000 K and
contains four 221-value planes in the same raw units as the factory table;
its center is 1023. All four LSC40 IFE module variants in this saved file
have the same golden reference, but their ambient curves differ. Some BPS
variants have a flat reference. LSC34 uses a flat 1024 reference. Do not
substitute a module or infer runtime selection merely from its name.

`shading.py` implements the qualified LSC40 calculation:

1. Divide the golden coefficient by the handset's factory measurement.
2. Multiply each channel by its ambient tuning gain.
3. Average the corrected Gr/Gb values, retaining separate R and B planes.

It retains the stock float32 operation order and requires nonzero decoded
10-bit measurements. This calculation is verified against actual AArch64
instructions in the owned stock `camera.qcom.so`: ratio/multiplication at
`0x68333c`–`0x6843e0` and hardware packing at `0x5529a4`–`0x552a90`.
Twelve cases cover both saved handset tables, all three ambient CCT meshes,
and scalar/NEON paths: 31,824 ratio, final-float and packed values match
exactly, with unchanged guards. The stock hardware packs Q10, rounding
ties away from zero and bounding positive gains to 1024–8191. Hardware
packing is separate from this host calculation.

Executing the stock resampler at `0x553d10`–`0x5546e0` with independent
horizontal/vertical ramps confirms a row-major 17 × 13 mesh. Eight cases
cover full-field, 2×/4× binning and a centered crop. The 2× mode has different
optimized grid margins even though it covers the same sensor field; it is
not bit-identical to full-field resampling. The current IMX586 driver uses
2× binning over the full 8000 × 6000 array. Sensor coordinates, runtime
module/AEC/CCT selection and the software ISP's mapping still require
qualification before applying these gains to either phone.

Evidence: flat `oneplus8-camera-stock-imx586-lsc40.json`,
`oneplus8-camera-lsc40-stock-qualify.py/json` and
`oneplus8-camera-lsc40-stock-geometry.py/json` artifacts. The original
binary/tuning remain in the existing backup; this work reads saved data,
exports no image pixels and performs no EEPROM writes. No shading
correction is deployed yet.

Run the bounded decoder and arithmetic regression suite with:

```sh
python3 -B -m unittest discover -v
```

### Software ISP lens-shading candidate

`software_profile.py` converts an explicitly selected LSC40 IFE table and a
saved handset measurement into the generic libcamera `Lsc` tuning format.
It preserves each CCT interval, applies the qualified calibration arithmetic,
and emits row-major RGB triplets with the corrected green planes merged.
The bounded decoder, arithmetic and profile suite now has 16 tests. The tuning
assembly checks preserve the color matrix, black level and per-unit autofocus
limits, and reject duplicate correction algorithms. These checks require PyYAML.
Generate each handset's profile separately; the selected module and branch
remain a development choice rather than proof of Android's runtime selection.

The candidate in `../libcamera-patches/lens-shading-candidate.nix` adds the
implementation to the exact deployed software-ISP patch stack. It does not
change either phone's configuration. The source patch is signed and passes
libcamera's style checker. It supports bounded meshes, CCT interval/gap
interpolation, native-array coordinates and analogue/output cropping. Both
CPU and GPU paths apply the RGB gains after black subtraction and before the
color matrix and gamma. This smooth-mesh approximation operates on linear
demosaiced RGB; it does not reproduce a full stock raw ISP or its padded grid.

The GPU caches a small floating-point texture and interpolates it explicitly,
requiring `GL_OES_texture_float` but no float-linear extension. Its texture
is released on stream stop. The CPU fallback retains the original fast path
when correction is disabled. Eight focused host tests pass, including real
shader readback against a scalar oracle, 80 CPU format/crop/matrix cases,
CCT boundaries, invalid tuning, autofocus regression and EGL resource cleanup.

The software mesh convention spans the native array's first/last pixel centres.
The current IMX586 mode bins the full 8000 × 6000 array to 4000 × 3000 with
zero analogue/digital crop offset and sensor flip register `0x0101 = 0`.
Binned sample centres are mapped into that native array; app rotation and zoom
must not rotate or rescale the calibration itself. This coordinate policy
still needs physical shading qualification. Raw AE/AWB statistics remain
uncorrected, and stock HDR, LED, strength and runtime profile selection are
not reproduced. Color/detail qualification and source pacing remain open.

The candidate installs `libexec/libcamera/lens-shading-gpu-check` and its small
synthetic shader fixture for a camera-free GPU check on the handset. It saves
no images and requires no board positioning. Actual tuning activation and
Chimera qualification precede any Crystal deployment.

### Declarative development profiles

`default.nix` assembles the normal front/rear sensor tuning. When supplied with
`lensShadingCalibration`, it adds the rear `Lsc` algorithm without replacing the
existing autofocus or color algorithms. The shared
`imx586-lsc40-development.json` contains only decoded numeric tuning facts and
selection provenance from the owned stock binary, not the binary itself.
Each machine's `camera-lsc.json` contains its own read-only factory measurement
and digest. No build or activation reads or writes the EEPROM.

The opt-in `mobile.oneplus8.camera.lensShading` option currently requires the
qualified GPU/autofocus patch stack. The `chimera-camera-lens-shading-*` and
`crystal-camera-lens-shading-*` Hydra profiles extend the accepted hardware
profiles, preserving Crystal's fingerprint stack. The normal hardware profiles
remain unchanged while real-camera shading and AE/AWB behavior are qualified.
The generated sensor document is JSON, a YAML subset accepted by libcamera.
