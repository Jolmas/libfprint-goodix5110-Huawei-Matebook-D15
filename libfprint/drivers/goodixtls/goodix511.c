/*
 * Goodix Tls driver for libfprint
 *
 * Copyright (C) 2021 Alexander Meiler <alex.meiler@protonmail.com>
 * Copyright (C) 2021 Matthieu CHARETTE <matthieu.charette@gmail.com>
 * Copyright (C) 2021 Natasha England-Elbro <ashenglandelbro@protonmail.com>
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */

#define FP_COMPONENT "goodixtls511"

#include "drivers/goodixtls/goodix5xx.h"

#include "goodix511.h"

#include <string.h>
#include <math.h>

#define GOODIX511_WIDTH 64
#define GOODIX511_HEIGHT 80
#define GOODIX511_SCAN_WIDTH 88
#define GOODIX511_FRAME_SIZE (GOODIX511_WIDTH * GOODIX511_HEIGHT)
/* For every 4 pixels there are 6 bytes and there are 8 extra start bytes
 * and 5 extra end */
#define GOODIX511_RAW_FRAME_SIZE 8 + (GOODIX511_HEIGHT * GOODIX511_SCAN_WIDTH) / 4 * 6 + 5
#define GOODIX511_CAP_FRAMES 1 /* Number of frames we capture per swipe */

typedef unsigned short Goodix511Pix;

struct _FpiDeviceGoodixTls511
{
  FpiDeviceGoodixTls parent;

  guint8 *otp;
  guint16 otp_len;
};

G_DECLARE_FINAL_TYPE(FpiDeviceGoodixTls511, fpi_device_goodixtls511, FPI,
                     DEVICE_GOODIXTLS511, FpiDeviceGoodixTls5xx);

G_DEFINE_TYPE(FpiDeviceGoodixTls511, fpi_device_goodixtls511,
              FPI_TYPE_DEVICE_GOODIXTLS5XX);

enum activate_states
{
  ACTIVATE_READ_AND_NOP,
  ACTIVATE_ENABLE_CHIP,
  ACTIVATE_NOP,
  ACTIVATE_CHECK_FW_VER,
  ACTIVATE_CHECK_PSK,
  ACTIVATE_RESET,
  ACTIVATE_SET_MCU_IDLE,
  ACTIVATE_READ_ODP,
  ACTIVATE_UPLOAD_MCU_CONFIG,
  ACTIVATE_SET_POWERDOWN_SCAN_FREQUENCY,
  ACTIVATE_NUM_STATES,
};

enum otp_write_states
{
  OTP_WRITE_1,
  OTP_WRITE_2,
  OTP_WRITE_3,
  OTP_WRITE_4,

  OTP_WRITE_NUM,
};

static guint16 otp_write_addrs[] = { 0x0220, 0x0236, 0x0238, 0x023a };

static void
otp_write_run(FpiSsm *ssm, FpDevice *dev)
{
  guint16 data = 0;
  FpiDeviceGoodixTls511 *self = FPI_DEVICE_GOODIXTLS511(dev);
  guint8 *otp = self->otp;
  const char *dac_env = g_getenv("GOODIX_DAC");
  if (dac_env && strlen(dac_env) == 8 && fpi_ssm_get_cur_state(ssm) == OTP_WRITE_1) {
    for (int i = 0; i < 4; i++) {
      char hx[3] = { dac_env[2 * i], dac_env[2 * i + 1], 0 };
      otp[46 + i] = (guint8) strtoul(hx, NULL, 16);
    }
    self->otp_len = 64;
  }

  switch (fpi_ssm_get_cur_state(ssm))
    {
    case OTP_WRITE_1:
      data = (46 < self->otp_len ? otp[46] : 0) << 4 | 8;
      break;

    case OTP_WRITE_2:
      data = (47 < self->otp_len ? otp[47] : 0);
      break;

    case OTP_WRITE_3:
      data = (48 < self->otp_len ? otp[48] : 0);
      break;

    case OTP_WRITE_4:
      data = (49 < self->otp_len ? otp[49] : 0);
      break;
    }

  fp_dbg("OTP write reg 0x%04x = 0x%04x", otp_write_addrs[fpi_ssm_get_cur_state(ssm)], data);
  goodix_send_write_sensor_register(dev, otp_write_addrs[fpi_ssm_get_cur_state(ssm)],
                                    data, goodixtls5xx_check_none, ssm);
  if (fpi_ssm_get_cur_state(ssm) == OTP_WRITE_NUM - 1)
    g_free(self->otp);
}

static void
read_otp_callback(FpDevice *dev, guint8 *data, guint16 len, gpointer ssm, GError *err)
{
  if (err)
    {
      fpi_ssm_mark_failed(ssm, err);
      return;
    }
  if (len < 32)
    {
      fpi_ssm_mark_failed(ssm, g_error_new(FP_DEVICE_ERROR, FP_DEVICE_ERROR_DATA_INVALID,
                                           "OTP is invalid (len: %d)", len));
      return;
    }
  FpiDeviceGoodixTls511 *self = FPI_DEVICE_GOODIXTLS511(dev);
  self->otp_len = len;
  self->otp = g_malloc0(MAX(64, len));
  memcpy(self->otp, data, len);
  {
    g_autofree gchar *hex = data_to_str(data, len);
    fp_dbg("OTP (%u bytes): %s", len, hex);
  }
  if (len < 64 && !g_getenv("GOODIX_DAC"))
    {
      /* LOCAL PATCH: GF_ST411SEC_APP_1211x parts return a 32-byte OTP with a
       * different layout; there are no DAC bytes at [46..49].  Writing the
       * GF511 DAC registers with garbage/zero saturates the sensor, so leave
       * the firmware defaults alone. */
      fp_dbg("short OTP (%u bytes): keeping firmware DAC defaults", len);
      g_clear_pointer(&self->otp, g_free);
      fpi_ssm_next_state(ssm);
      return;
    }
  FpiSsm *otp_ssm = fpi_ssm_new(dev, otp_write_run, OTP_WRITE_NUM);
  fpi_ssm_start_subsm(ssm, otp_ssm);
}

/* -------------------------------------------------------------------------- */
/* Activation state machine                                                   */
/* -------------------------------------------------------------------------- */

static void
activate_run_state(FpiSsm *ssm, FpDevice *dev)
{
  switch (fpi_ssm_get_cur_state(ssm))
    {
    case ACTIVATE_READ_AND_NOP:
      /* Nop seems to clear the previous command buffer. But we are
       * unable to do so. */
      goodix_start_read_loop(dev);
      goodix_send_nop(dev, goodixtls5xx_check_none, ssm);
      break;

    case ACTIVATE_ENABLE_CHIP:
      goodix_send_enable_chip(dev, TRUE, goodixtls5xx_check_none, ssm);
      break;

    case ACTIVATE_NOP:
      goodix_send_nop(dev, goodixtls5xx_check_none, ssm);
      break;

    case ACTIVATE_CHECK_FW_VER:
      goodix_send_query_firmware_version(dev, goodixtls5xx_check_firmware_version, ssm);
      break;

    case ACTIVATE_CHECK_PSK:
      goodix_send_preset_psk_read(dev, GOODIX_511_PSK_FLAGS, 0,
                                  goodixtls5xx_check_preset_psk_read, ssm);
      break;

    case ACTIVATE_RESET:
      goodix_send_reset(dev, TRUE, 20, goodixtls5xx_check_reset, ssm);
      break;

    case ACTIVATE_SET_MCU_IDLE:
      goodix_send_mcu_switch_to_idle_mode(dev, 20, goodixtls5xx_check_none, ssm);
      break;

    case ACTIVATE_READ_ODP:
      goodix_send_read_otp(dev, read_otp_callback, ssm);
      break;

    case ACTIVATE_UPLOAD_MCU_CONFIG:
      goodix_send_upload_config_mcu(dev, (guint8 *) goodix_511_config,
                                    sizeof(goodix_511_config), NULL,
                                    goodixtls5xx_check_config_upload, ssm);
      break;

    case ACTIVATE_SET_POWERDOWN_SCAN_FREQUENCY:
      goodix_send_set_powerdown_scan_frequency(
          dev, 100, goodixtls5xx_check_powerdown_scan_freq, ssm);
      break;
    }
}

const guint8 fdt_switch_state_mode[] = {
  0x01, 0x80, 0xaf, 0x80, 0xbf, 0x80, 0xa4, 0x80, 0xb8, 0x80, 0xa8, 0x80, 0xb7,
};

static void
goodix511_activate (FpDevice *dev, FpiSsm *parent_ssm)
{
  fpi_ssm_start_subsm (parent_ssm,
                       fpi_ssm_new (dev, activate_run_state,
                                    ACTIVATE_NUM_STATES));
}

static void
fpi_device_goodixtls511_init(FpiDeviceGoodixTls511 *self)
{
}
static GoodixTls5xxMcuConfig
get_mcu_config(void)
{
  GoodixTls5xxMcuConfig cfg;

  cfg.free_fn = NULL;
  cfg.data = fdt_switch_state_mode;
  cfg.data_len = sizeof(fdt_switch_state_mode);
  return cfg;
}

/* LOCAL PATCH: the sensor geometry depends on the part.  Stock GF511 sends
 * 88x80 (10573 B raw); the GF_ST411SEC_APP_12118 build on Huawei MateBook
 * 14 2021 (27c6:5110) sends 132x112 (22189 B raw) with a 1px dead border. */
static FpImage *
crop_frame(guint8 *frame)
{
  FpiDeviceGoodixTls5xxClass *cls =
      g_type_class_peek(fpi_device_goodixtls511_get_type());
  int sw = cls->scan_width, sh = cls->scan_height;
  int x0, y0, w, h;

  if (sw == GOODIX511_SCAN_WIDTH)
    {
      x0 = 0; y0 = 0; w = GOODIX511_WIDTH; h = GOODIX511_HEIGHT;
    }
  else
    {
      x0 = 2; y0 = 2; w = sw - 4; h = sh - 4;
    }

  FpImage *img = fp_image_new(w, h);

  img->flags |= FPI_IMAGE_PARTIAL;
  for (int y = 0; y != h; ++y)
    for (int x = 0; x != w; ++x)
      img->data[x + y * w] = frame[(x + x0) + (y + y0) * sw];
  return img;
}

static void
fpi_device_goodixtls511_class_init(FpiDeviceGoodixTls511Class *class)
{
  FpiDeviceGoodixTlsClass *gx_class = FPI_DEVICE_GOODIXTLS_CLASS(class);
  FpDeviceClass *dev_class = FP_DEVICE_CLASS(class);
  FpiDeviceGoodixTls5xxClass *xx_cls = FPI_DEVICE_GOODIXTLS5XX_CLASS(class);

  xx_cls->get_mcu_cfg = get_mcu_config;
  xx_cls->process_frame = crop_frame;
  xx_cls->scan_height = GOODIX511_HEIGHT;
  xx_cls->scan_width = GOODIX511_SCAN_WIDTH;
  xx_cls->firmware_version = GOODIX_511_FIRMWARE_VERSION;
  xx_cls->reset_number = GOODIX_511_RESET_NUMBER;
  xx_cls->activate = goodix511_activate;

  gx_class->interface = GOODIX_511_INTERFACE;
  gx_class->ep_in = GOODIX_511_EP_IN;
  gx_class->ep_out = GOODIX_511_EP_OUT;

  dev_class->id = "goodixtls511";
  dev_class->full_name = "Goodix TLS Fingerprint Sensor 511";
  dev_class->type = FP_DEVICE_TYPE_USB;
  dev_class->id_table = id_table;

  /* 20 enrollment stages: validated by SIGFM benchmark — reducing to 15
   * raises FRR by ~12 pp; reducing to 10 raises FRR by ~23 pp; increasing
   * to 30 shows no improvement.  The Windows driver uses 20 as well. */
  dev_class->nr_enroll_stages = 6; /* LOCAL PATCH: 132x112 sensor covers more area per touch */

  dev_class->scan_type = FP_SCAN_TYPE_PRESS;
  dev_class->temp_hot_seconds = -1; /* sensor has no overcurrent risk */

  fpi_device_class_auto_initialize_features(dev_class);
}
