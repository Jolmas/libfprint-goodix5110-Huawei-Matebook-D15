# Minimal libfprint for Goodix 27c6:5110 (reset 2048)

A reduced libfprint 1.94.9 tree that builds **only** the Goodix TLS Fingerprint
Sensor 511 driver (`27c6:5110`) with firmware `GF_ST411SEC_APP_12117` on
Debian 13 (trixie).

## Specifications

- Laptop: Huawei MateBook D15 (DMI: `BOHK-WAX9X`, version `M1050`, family
  `MateBook D`)
- Fingerprint sensor: Goodix TLS Fingerprint Sensor 511, USB ID `27c6:5110`
- Sensor firmware: `GF_ST411SEC_APP_12117`
- Operating system: Debian 13 (trixie), x86_64

## Origin

- Base code: `https://github.com/buxel/libfprint`, commit
  `8c3674092ed29bfc6bf0fcf73b24fd821393508c`.
- **Only functional change**: `GOODIX_511_RESET_NUMBER = 2048` in
  `libfprint/drivers/goodixtls/goodix511.h` (the value 1024 from the original
  patch only works on the MateBook with firmware 12118).

## Build and install

```bash
./scripts/build.sh          # run as a normal user
sudo ./scripts/install.sh   # installs to /usr/local/lib/x86_64-linux-gnu
```

`build.sh` configures Meson with `-Ddrivers=goodixtls511` and checks that the
resulting `.so` contains `FpiDeviceGoodixTls511`.

## Verification

```bash
fprintd-list $USER
fprintd-enroll -f right-index-finger $USER   # 6 touches
fprintd-verify $USER
```

Verified on this machine: `Goodix TLS Fingerprint Sensor 511`, successful
enrollment (6 × `enroll-stage-passed` + `enroll-completed`) and `verify-match`.
PAM with `pam_fprintd.so` is enabled in `/etc/pam.d/common-auth`.
