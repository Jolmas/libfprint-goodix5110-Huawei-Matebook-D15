# libfprint mínimo para Goodix 27c6:5110 (reset 2048)

Árbol reducido de libfprint 1.94.9 que compila **solo** el driver
Goodix TLS Fingerprint Sensor 511 (`27c6:5110`) con firmware
`GF_ST411SEC_APP_12117` en Debian 13 (trixie).

## Origen

- Código base: `https://github.com/buxel/libfprint`,
  commit `8c3674092ed29bfc6bf0fcf73b24fd821393508c`.
- Drivers, tests, ejemplos, documentación y utilidades de otros lectores
  eliminados. Quedan el núcleo de libfprint, NBIS (que usa el núcleo) y
  `libfprint/drivers/goodixtls/`.
- **Única corrección funcional**: `GOODIX_511_RESET_NUMBER = 2048` en
  `libfprint/drivers/goodixtls/goodix511.h` (el valor 1024 del parche
  original solo sirve para el MateBook con firmware 12118).

## Compilar e instalar

```bash
./scripts/build.sh          # como usuario normal
sudo ./scripts/install.sh   # instala sobre /usr/local/lib/x86_64-linux-gnu
```

`build.sh` configura Meson con `-Ddrivers=goodixtls511` y comprueba que el
`.so` resultante contiene `FpiDeviceGoodixTls511`.

## Verificación

```bash
fprintd-list $USER
fprintd-enroll -f right-index-finger $USER   # 6 toques
fprintd-verify $USER
```

 Estado verificado en esta máquina: `Goodix TLS Fingerprint Sensor 511`,
 enroll correcto (6 × `enroll-stage-passed` + `enroll-completed`) y
 `verify-match`. PAM con `pam_fprintd.so` activo en `/etc/pam.d/common-auth`.

## Subir a GitHub

El repositorio tiene **97 archivos** (por debajo del límite de 100 del
uploader web de GitHub). Antes de subirlo, comprueba que no existe el
directorio `build/` generado por `build.sh`: está ignorado por `.gitignore`
pero no debe incluirse en la subida.

El remoto `origin` apunta al proyecto upstream (`buxel/libfprint`); cambia
el remoto a tu propio repositorio antes de hacer `git push`.
