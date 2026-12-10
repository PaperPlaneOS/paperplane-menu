/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: xfer. */
#include "qrcodegen.h"
#include "xfer.h"
#include "unit.h"

/* PaperPlane's file transfer summary (src/features/xfer.h), and the QR code of an address. */
void test_xfer(void)
{
	struct pp_xfer_summary s;
	const char *t = "state=on\npid=42\nurl=http://192.0.2.20/\nip=192.0.2.20\nport=80\nuser=paperplane\nclients=2\n"
	                "uploading=1\nupload_name_hex=506f6b656d6f6e20c3a92e676261\nupload_done=1048576\nupload_total=4194304\n"
	                "uploads=3\nuploaded_bytes=99\ngen=5\n";
	pp_xfer_parse_summary(t, strlen(t), &s);
	CHECK(s.valid && s.state == XFER_ON);
	CHECK(!strcmp(s.url, "http://192.0.2.20/") && !strcmp(s.user, "paperplane"));
	CHECK(s.clients == 2 && s.uploading == 1 && s.uploads == 3);
	CHECK(!strcmp(s.upload_name, "Pokemon \xc3\xa9.gba"));
	CHECK(s.upload_done == 1048576 && s.upload_total == 4194304);
	t = "state=off\nerror=no_wifi\n";
	pp_xfer_parse_summary(t, strlen(t), &s);
	CHECK(s.state == XFER_OFF && !strcmp(s.error, "no_wifi") && !s.url[0]);
	t = "state=starting";
	pp_xfer_parse_summary(t, strlen(t), &s);
	CHECK(s.state == XFER_STARTING);
	t = "state=failed\nupload_name_hex=zz\nupload_total=\n";
	pp_xfer_parse_summary(t, strlen(t), &s);
	CHECK(s.state == XFER_FAILED && !s.upload_name[0] && s.upload_total == 0);
	/* The longest address: version 2 at level M (25 modules), drawn in 216 px at 6 px a module. */
	uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(10)], tmp[sizeof qr];
	CHECK(qrcodegen_encodeText("http://255.255.255.255:65535/", tmp, qr, qrcodegen_Ecc_MEDIUM, 1, 10, qrcodegen_Mask_AUTO, true));
	CHECK(qrcodegen_getSize(qr) <= 29);
	CHECK(qrcodegen_encodeText("http://192.0.2.20/", tmp, qr, qrcodegen_Ecc_MEDIUM, 1, 10, qrcodegen_Mask_AUTO, true));
	CHECK(qrcodegen_getSize(qr) == 25);

	/* The QR code's text: the address and the login token, so a phone that scans it is logged in. */
	char text[128];
	CHECK_EQ(pp_xfer_qr_text("http://192.0.2.20/", "7m2pq9x4tk3hv8wd", text, sizeof text), 1);
	CHECK_STR(text, "http://192.0.2.20/?k=7m2pq9x4tk3hv8wd");
	CHECK_EQ(pp_xfer_qr_text("http://192.0.2.200:8080/", "0123456789abcdef", text, sizeof text), 1);
	CHECK_STR(text, "http://192.0.2.200:8080/?k=0123456789abcdef");
	/* No token, or not one (length, case, other bytes, a line end): the address alone, as before. */
	static const char *const not_tokens[] = { "", "7m2pq9x4tk3hv8w", "7m2pq9x4tk3hv8wdx", "7M2PQ9X4TK3HV8WD",
	                                          "7m2pq9x4tk3hv8w-", "7m2pq9x4tk3hv8w\n", "7m2pq9x4&k3hv8wd" };
	for (size_t i = 0; i < sizeof not_tokens / sizeof not_tokens[0]; i++) {
		CHECK_EQ(pp_xfer_qr_text("http://192.0.2.20/", not_tokens[i], text, sizeof text), 0);
		CHECK_STR(text, "http://192.0.2.20/");
	}
	/* Only after the root address; never cut: too small a buffer gives nothing. */
	CHECK_EQ(pp_xfer_qr_text("http://192.0.2.20/?x=1", "7m2pq9x4tk3hv8wd", text, sizeof text), 0);
	CHECK_EQ(pp_xfer_qr_text("", "7m2pq9x4tk3hv8wd", text, sizeof text), 0);
	CHECK_STR(text, "");
	CHECK_EQ(pp_xfer_qr_text("http://192.0.2.20/", "7m2pq9x4tk3hv8wd", text, 30), -1);
	CHECK_STR(text, "");
	/* The longest address with the token: version 4 at level M (33 modules; only with a port, which
	 * ppxfer never sets: 3 px a module at 640x480, the layout rule's least); on port 80 every address
	 * is version 3 (29). */
	CHECK_EQ(pp_xfer_qr_text("http://255.255.255.255:65535/", "0123456789abcdef", text, sizeof text), 1);
	CHECK(qrcodegen_encodeText(text, tmp, qr, qrcodegen_Ecc_MEDIUM, 1, 10, qrcodegen_Mask_AUTO, true));
	CHECK_EQ(qrcodegen_getSize(qr), 33);
	CHECK_EQ(pp_xfer_qr_text("http://192.0.2.200/", "0123456789abcdef", text, sizeof text), 1);
	CHECK(qrcodegen_encodeText(text, tmp, qr, qrcodegen_Ecc_MEDIUM, 1, 10, qrcodegen_Mask_AUTO, true));
	CHECK_EQ(qrcodegen_getSize(qr), 29);
	CHECK_EQ(pp_xfer_qr_text("http://192.0.2.20/", "7m2pq9x4tk3hv8wd", text, sizeof text), 1);
	CHECK(qrcodegen_encodeText(text, tmp, qr, qrcodegen_Ecc_MEDIUM, 1, 10, qrcodegen_Mask_AUTO, true));
	CHECK_EQ(qrcodegen_getSize(qr), 29);
}
