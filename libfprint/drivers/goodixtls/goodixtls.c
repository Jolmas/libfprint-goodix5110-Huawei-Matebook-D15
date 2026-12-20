/* OpenSSL transport for Goodix TLS fingerprint sensors.
   Replaces the GnuTLS transport: GnuTLS hard-caps TLS records at 16384
   (GNUTLS_E_RECORD_OVERFLOW), but Goodix sends a ~22 KiB image in ONE record.
   Same public API as the GnuTLS version. PSK + TLS1.2 + PSK-AES128-GCM-SHA256. */
#include <string.h>
#include <gio/gio.h>
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/core_names.h>

#include "fpi-log.h"
#include "goodixtls.h"

#define GOODIX_TLS_CIPHERSUITE "PSK-AES128-GCM-SHA256"

guint8 goodix_tls_psk[64];
guint16 goodix_tls_psk_len = 32;

/* ------------------------------------------------------------------ PSK */
static unsigned int
psk_server_cb(SSL *ssl, const char *identity, unsigned char *psk,
              unsigned int max_psk_len)
{
  (void) ssl; (void) identity;
  unsigned int n = goodix_tls_psk_len;
  if (n > max_psk_len) n = max_psk_len;
  memcpy(psk, goodix_tls_psk, n);
  return n;
}

/* flush everything OpenSSL wants to send into out_buf */
static void
flush_out(GoodixTlsServer *self)
{
  guint8 tmp[16384];
  int n;
  while ((n = BIO_read(SSL_get_wbio(self->session), tmp, sizeof(tmp))) > 0)
    g_byte_array_append(self->out_buf, tmp, n);
}

/* ------------------------------------------------------------------ init */
gboolean
goodix_tls_server_init(GoodixTlsServer *self, GError **error)
{
  self->in_buf = g_byte_array_new();
  self->out_buf = g_byte_array_new();
  self->handshake_done = FALSE;

  SSL_library_init();

  self->ctx = SSL_CTX_new(TLS_server_method());
  if (!self->ctx) { g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "SSL_CTX_new"); return FALSE; }

  SSL_CTX_set_min_proto_version(self->ctx, TLS1_2_VERSION);
  SSL_CTX_set_max_proto_version(self->ctx, TLS1_2_VERSION);
  SSL_CTX_use_psk_identity_hint(self->ctx, "Client_identity");
  SSL_CTX_set_psk_server_callback(self->ctx, psk_server_cb);
  SSL_CTX_set_cipher_list(self->ctx, GOODIX_TLS_CIPHERSUITE);

  self->session = SSL_new(self->ctx);
  if (!self->session) { g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "SSL_new"); return FALSE; }

  BIO *rbio = BIO_new(BIO_s_mem());
  BIO *wbio = BIO_new(BIO_s_mem());
  BIO_set_mem_eof_return(rbio, -1);
  SSL_set_bio(self->session, rbio, wbio);
  SSL_set_accept_state(self->session);
  SSL_set_read_ahead(self->session, 1);

  fp_dbg("OpenSSL TLS server initialised (PSK-AES128-GCM-SHA256, TLS1.2)");
  return TRUE;
}


/* ------------------------------------------------- manual record layer
 * The sensor sends the fingerprint image as ONE TLS 1.2 application-data
 * record of ~22 KiB, which violates the 16 KiB+overhead limit enforced by
 * both GnuTLS (-417) and OpenSSL (ENCRYPTED_LENGTH_TOO_LONG).  After the
 * handshake (done by OpenSSL) we therefore derive the record keys ourselves
 * (TLS1.2 PRF-SHA256 over the master secret) and decrypt AES-128-GCM records
 * from the sensor (= TLS client) without any size limit. */

static gboolean
derive_client_keys(GoodixTlsServer *self)
{
  SSL_SESSION *sess = SSL_get_session(self->session);
  guint8 master[48], cr[32], sr[32], seed[13 + 64], kb[40];
  size_t mlen;

  if (!sess) return FALSE;
  mlen = SSL_SESSION_get_master_key(sess, master, sizeof(master));
  if (mlen != 48) return FALSE;
  if (SSL_get_client_random(self->session, cr, 32) != 32) return FALSE;
  if (SSL_get_server_random(self->session, sr, 32) != 32) return FALSE;

  memcpy(seed, "key expansion", 13);
  memcpy(seed + 13, sr, 32);
  memcpy(seed + 45, cr, 32);

  EVP_KDF *kdf = EVP_KDF_fetch(NULL, "TLS1-PRF", NULL);
  if (!kdf) return FALSE;
  EVP_KDF_CTX *kctx = EVP_KDF_CTX_new(kdf);
  EVP_KDF_free(kdf);
  if (!kctx) return FALSE;
  OSSL_PARAM params[4] = {
    OSSL_PARAM_construct_utf8_string(OSSL_KDF_PARAM_DIGEST, (char *) "SHA256", 0),
    OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_SECRET, master, mlen),
    OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_SEED, seed, sizeof(seed)),
    OSSL_PARAM_construct_end(),
  };
  int ok = EVP_KDF_derive(kctx, kb, sizeof(kb), params);
  EVP_KDF_CTX_free(kctx);
  if (ok <= 0) return FALSE;

  /* AES-128-GCM key block: client_key[16] server_key[16] client_iv[4] server_iv[4] */
  memcpy(self->client_key, kb, 16);
  memcpy(self->client_salt, kb + 32, 4);
  self->read_seq = 1; /* seq 0 under the new keys was the client Finished */
  OPENSSL_cleanse(master, sizeof(master));
  OPENSSL_cleanse(kb, sizeof(kb));
  return TRUE;
}

static int
gcm_open(GoodixTlsServer *self, guint64 seq, guint8 type, const guint8 *rec,
         guint32 rec_len, guint8 *out)
{
  /* rec = explicit_nonce[8] | ciphertext | tag[16] */
  if (rec_len < 8 + 16) return -1;
  guint32 plen = rec_len - 8 - 16;
  guint8 nonce[12], aad[13];
  int outl = 0, fl = 0, ok;

  memcpy(nonce, self->client_salt, 4);
  memcpy(nonce + 4, rec, 8);
  for (int i = 0; i < 8; i++) aad[i] = (seq >> (56 - 8 * i)) & 0xff;
  aad[8] = type; aad[9] = 0x03; aad[10] = 0x03;
  aad[11] = plen >> 8; aad[12] = plen & 0xff;

  EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
  ok = EVP_DecryptInit_ex(c, EVP_aes_128_gcm(), NULL, NULL, NULL)
    && EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_IVLEN, 12, NULL)
    && EVP_DecryptInit_ex(c, NULL, NULL, self->client_key, nonce)
    && EVP_DecryptUpdate(c, NULL, &outl, aad, 13)
    && EVP_DecryptUpdate(c, out, &outl, rec + 8, plen)
    && EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, 16, (void *) (rec + 8 + plen))
    && EVP_DecryptFinal_ex(c, out + outl, &fl) > 0;
  EVP_CIPHER_CTX_free(c);
  return ok ? (int) plen : -1;
}

/* ------------------------------------------------------------ client write */
int
goodix_tls_client_write(GoodixTlsServer *self, guint8 *data, guint16 length)
{
  if (length == 0) return 0;
  if (data) {
    guint8 t = data[0];
    if (!self->handshake_done && !(t==0x14||t==0x15||t==0x16||t==0x17)) return length;
  }
  if (self->handshake_done) {
    /* post-handshake: bypass OpenSSL record layer (size limit) */
    g_byte_array_append(self->in_buf, data, length);
    return length;
  }
  BIO_write(SSL_get_rbio(self->session), data, length);

  if (!self->handshake_done) {
    int r = SSL_accept(self->session);
    flush_out(self);
    if (r == 1) {
      self->handshake_done = TRUE;
      g_byte_array_set_size(self->in_buf, 0);
      if (!derive_client_keys(self)) { fp_err("TLS key derivation failed"); return -1; }
      if (BIO_ctrl_pending(SSL_get_rbio(self->session)) > 0 || SSL_has_pending(self->session))
        fp_warn("TLS: data pending inside OpenSSL after handshake (ignored)");
      fp_dbg("OpenSSL handshake complete, manual record layer armed (%s)",
             SSL_get_cipher_name(self->session));
    }
    else {
      int err = SSL_get_error(self->session, r);
      if (err != SSL_ERROR_WANT_READ && err != SSL_ERROR_WANT_WRITE) {
        unsigned long e = ERR_get_error();
        char msg[256]; ERR_error_string_n(e, msg, sizeof(msg));
        fp_err("SSL_accept error %d: %s", err, msg);
        return -1;
      }
    }
  }
  flush_out(self);
  return length;
}

/* ------------------------------------------------------------ client read */
int
goodix_tls_client_read(GoodixTlsServer *self, guint8 *data, guint16 length)
{
  guint16 to_copy = (guint16) MIN((guint)length, self->out_buf->len);
  if (to_copy == 0) return 0;
  memcpy(data, self->out_buf->data, to_copy);
  g_byte_array_remove_range(self->out_buf, 0, to_copy);
  return to_copy;
}

/* ------------------------------------------------------------ server read */
int
goodix_tls_server_read(GoodixTlsServer *self, guint8 *data, guint32 length,
                       GError **error)
{
  if (!self->handshake_done) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "TLS read before handshake");
    return -1;
  }
  for (;;) {
    GByteArray *b = self->in_buf;
    if (b->len < 5) return 0;
    guint8 type = b->data[0];
    guint32 rlen = (b->data[3] << 8) | b->data[4];
    if (b->data[1] != 0x03 || b->data[2] != 0x03) {
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                  "TLS: bad record header %02x %02x %02x", b->data[0], b->data[1], b->data[2]);
      g_byte_array_set_size(b, 0);
      return -1;
    }
    if (b->len < 5 + rlen) return 0; /* incomplete */

    guint8 *plain = g_malloc(rlen ? rlen : 1);
    int n = -1;
    guint64 used = 0;
    for (guint64 s = self->read_seq; s < self->read_seq + 16 && n < 0; s++) {
      n = gcm_open(self, s, type, b->data + 5, rlen, plain);
      used = s;
    }
    g_byte_array_remove_range(b, 0, 5 + rlen);
    if (n < 0) {
      g_free(plain);
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                  "TLS: record (type %u, len %u) failed to authenticate", type, rlen);
      return -1;
    }
    if (used != self->read_seq)
      fp_warn("TLS: record seq resynced %" G_GUINT64_FORMAT " -> %" G_GUINT64_FORMAT,
              self->read_seq, used);
    self->read_seq = used + 1;

    if (type == 0x17) {
      fp_dbg("TLS: decrypted application record seq=%" G_GUINT64_FORMAT " len=%d", used, n);
      if ((guint32) n > length) n = length;
      memcpy(data, plain, n);
      g_free(plain);
      return n;
    }
    if (type == 0x15) {
      fp_warn("TLS: alert from sensor: level %u desc %u", n > 0 ? plain[0] : 0, n > 1 ? plain[1] : 0);
      g_free(plain);
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "TLS alert from sensor");
      return -1;
    }
    g_free(plain); /* ignore other record types */
  }
}

/* --------------------------------------------------------------- deinit */
gboolean
goodix_tls_server_deinit(GoodixTlsServer *self, GError **error)
{
  (void) error;
  if (self->session) { SSL_shutdown(self->session); SSL_free(self->session); self->session = NULL; }
  if (self->ctx) { SSL_CTX_free(self->ctx); self->ctx = NULL; }
  if (self->in_buf) { g_byte_array_unref(self->in_buf); self->in_buf = NULL; }
  if (self->out_buf) { g_byte_array_unref(self->out_buf); self->out_buf = NULL; }
  return TRUE;
}
