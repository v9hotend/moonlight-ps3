#include "identity.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include <psa/crypto.h>
#include <mbedtls/pk.h>
#include <mbedtls/rsa.h>
#include <mbedtls/x509_crt.h>

extern "C" void arc4random_buf(void *buf, size_t n);  // ports/ps3 (hardware RNG)

static int rng(void *, unsigned char *out, size_t len)
{
	arc4random_buf(out, len);
	return 0;
}

bool read_file(const std::string &path, std::string &out)
{
	FILE *f = fopen(path.c_str(), "rb");
	if (!f)
		return false;
	out.clear();
	char buf[4096];
	size_t n;
	while ((n = fread(buf, 1, sizeof buf, f)) > 0)
		out.append(buf, n);
	fclose(f);
	return true;
}

bool write_file(const std::string &path, const std::string &data)
{
	FILE *f = fopen(path.c_str(), "wb");
	if (!f)
		return false;
	bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
	ok = fclose(f) == 0 && ok;
	return ok;
}

static bool generate(ClientIdentity &out, std::string &error)
{
	mbedtls_pk_context key;
	mbedtls_x509write_cert crt;
	mbedtls_pk_init(&key);
	mbedtls_x509write_crt_init(&crt);
	bool ok = false;
	int r;
	unsigned char pem[16384];
	char tbuf[2][16];
	unsigned char serial[8];

	if ((r = mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_RSA))) != 0 ||
	    (r = mbedtls_rsa_gen_key(mbedtls_pk_rsa(key), rng, NULL, 2048, 65537)) != 0) {
		error = "RSA key generation failed: " + std::to_string(r);
		goto done;
	}

	// Self-signed, valid for 20 years from 2026 (the PS3 clock may be wrong, so use fixed dates).
	snprintf(tbuf[0], sizeof tbuf[0], "20260101000000");
	snprintf(tbuf[1], sizeof tbuf[1], "20460101000000");
	arc4random_buf(serial, sizeof serial);
	serial[0] &= 0x7f;  // keep the serial positive
	mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
	mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
	mbedtls_x509write_crt_set_subject_key(&crt, &key);
	mbedtls_x509write_crt_set_issuer_key(&crt, &key);
	if ((r = mbedtls_x509write_crt_set_subject_name(&crt, "CN=NVIDIA GameStream Client")) != 0 ||
	    (r = mbedtls_x509write_crt_set_issuer_name(&crt, "CN=NVIDIA GameStream Client")) != 0 ||
	    (r = mbedtls_x509write_crt_set_serial_raw(&crt, serial, sizeof serial)) != 0 ||
	    (r = mbedtls_x509write_crt_set_validity(&crt, tbuf[0], tbuf[1])) != 0 ||
	    (r = mbedtls_x509write_crt_pem(&crt, pem, sizeof pem, rng, NULL)) != 0) {
		error = "certificate creation failed: " + std::to_string(r);
		goto done;
	}
	out.cert_pem = (const char *)pem;

	if ((r = mbedtls_pk_write_key_pem(&key, pem, sizeof pem)) != 0) {
		error = "key export failed: " + std::to_string(r);
		goto done;
	}
	out.key_pem = (const char *)pem;
	memset(pem, 0, sizeof pem);
	ok = true;

done:
	mbedtls_x509write_crt_free(&crt);
	mbedtls_pk_free(&key);
	return ok;
}

bool load_or_create_identity(const std::string &dir, ClientIdentity &out, std::string &error)
{
	psa_crypto_init();
	std::string cert_path = dir + "/client.crt", key_path = dir + "/client.key";
	if (read_file(cert_path, out.cert_pem) && read_file(key_path, out.key_pem) &&
	    out.cert_pem.find("BEGIN CERTIFICATE") != std::string::npos &&
	    out.key_pem.find("PRIVATE KEY") != std::string::npos)
		return true;

	if (!generate(out, error))
		return false;
	if (!write_file(key_path, out.key_pem) || !write_file(cert_path, out.cert_pem)) {
		error = "cannot save the client certificate in " + dir;
		return false;
	}
	return true;
}
