/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests: pp-raproxy's pure parts (src/raproxy/rap_text.h): form parameters, hashes, what it reads from and changes
 * in RetroAchievements' JSON. */
#include "rap_text.h"
#include "unit.h"

void test_raproxy_form(void)
{
	char v[40];
	const char *f = "r=login2&u=A%20b%2Bc&p=x+y&ab=1&b=2&e=";
	CHECK(rap_param(f, "u", v, sizeof v));
	CHECK_STR(v, "A b+c");
	CHECK(rap_param(f, "p", v, sizeof v));
	CHECK_STR(v, "x y");
	CHECK(rap_param(f, "b", v, sizeof v)); /* not ab */
	CHECK_STR(v, "2");
	CHECK(rap_param(f, "e", v, sizeof v)); /* there, and empty */
	CHECK_STR(v, "");
	CHECK(!rap_param(f, "z", v, sizeof v));
	CHECK_STR(v, "");
	CHECK(rap_param("a=%zz%4", "a", v, sizeof v)); /* not an escape: as it is */
	CHECK_STR(v, "%zz%4");
	CHECK(rap_param("a=123456789", "a", v, 5));
	CHECK_STR(v, "1234");
	static const struct { const char *form, *key, *value, *want; } set[] = {
		{ "a=1&t=old&b=2", "t", "n&w", "a=1&t=n%26w&b=2" }, { "a=1", "t", "x", "a=1&t=x" }, { "", "t", "x", "t=x" },
		{ "a=1&t=old&b=2", "t", NULL, "a=1&b=2" }, { "t=old&b=2", "t", NULL, "b=2" }, { "a=1&t=old", "t", NULL, "a=1" },
		{ "t=old", "t", NULL, "" }, { "a=1", "t", NULL, "a=1" },
	};
	for (size_t i = 0; i < sizeof set / sizeof set[0]; i++) {
		char *s = rap_form_set(set[i].form, set[i].key, set[i].value);
		CHECK_STR(s, set[i].want);
		free(s);
	}
	rap_key("Te St_9-/..", v, sizeof v);
	CHECK_STR(v, "te%20st_9-%2f%2e%2e");
}

void test_raproxy_hashes(void)
{
	unsigned char d[32];
	char h[130], big[200];
	rap_sha256("abc", 3, d); /* FIPS 180-4's examples */
	rap_hex(d, 32, h);
	CHECK_STR(h, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
	rap_sha256("", 0, d);
	rap_hex(d, 32, h);
	CHECK_STR(h, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
	rap_sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, d);
	rap_hex(d, 32, h);
	CHECK_STR(h, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
	rap_hmac_sha256("Jefe", 4, "what do ya want for nothing?", 28, d); /* RFC 4231, case 2 */
	rap_hex(d, 32, h);
	CHECK_STR(h, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
	memset(big, 0xaa, 131); /* case 6: a key longer than a block */
	rap_hmac_sha256(big, 131, "Test Using Larger Than Block-Size Key - Hash Key First", 54, d);
	rap_hex(d, 32, h);
	CHECK_STR(h, "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
	rap_md5("12345678901234567890123456789012345678901234567890123456789012345678901234567890", 80, d); /* RFC 1321's */
	rap_hex(d, 16, h);
	CHECK_STR(h, "57edf4a22be3c955ac49da2e2107b67a");
	rap_md5("", 0, d);
	rap_hex(d, 16, h);
	CHECK_STR(h, "d41d8cd98f00b204e9800998ecf8427e");
	static const char *const b64[] = { "", "Zg==", "Zm8=", "Zm9v", "Zm9vYg==", "Zm9vYmE=", "Zm9vYmFy" }; /* RFC 4648's */
	for (size_t i = 0; i < 7; i++) {
		rap_base64((const unsigned char *)"foobar", i, h);
		CHECK_STR(h, b64[i]);
	}
}

void test_raproxy_json(void)
{
	struct rap_reply r;
	const char *no = "{\"Success\":false,\"Status\":401,\"Code\":\"invalid_credentials\",\"Error\":\"Invalid user\\/token combination.\"}";
	rap_reply_read(no, strlen(no), &r);
	CHECK(r.json && !r.success);
	CHECK_STR(r.code, "invalid_credentials");
	CHECK_STR(r.error, "Invalid user/token combination.");
	rap_reply_read("<html>", 6, &r);
	CHECK(!r.json && !r.success);
	rap_reply_read("[true]", 6, &r);
	CHECK(!r.json);

	size_t n;
	const char *sets = "{\"Success\":true,\"Sets\":[{\"Achievements\":[{\"ID\":1,\"Flags\":5},{\"ID\":2,\"Flags\":3,\"M\":\"],{\"},{\"ID\":3}]},"
	                   "{\"Achievements\":[]},{\"X\":1},{\"Achievements\":[{\"ID\":101000001,\"Flags\":3}],\"L\":[4]}],\"Z\":1}";
	char *t = rap_filter_defs(sets, strlen(sets), &n);
	CHECK_STR(t, "{\"Success\":true,\"Sets\":[{\"Achievements\":[{\"ID\":2,\"Flags\":3,\"M\":\"],{\"},{\"ID\":3}]},{\"Achievements\":[]},{\"X\":1},"
	             "{\"Achievements\":[],\"L\":[4]}],\"Z\":1}");
	CHECK_EQ(n, strlen(t));
	free(t);
	const char *patch = "{\"PatchData\":{\"Achievements\":[{\"ID\":101000001},{\"ID\":7,\"Flags\":5}]}}";
	t = rap_filter_defs(patch, strlen(patch), &n);
	CHECK_STR(t, "{\"PatchData\":{\"Achievements\":[{\"ID\":7,\"Flags\":5}]}}");
	free(t);
	CHECK(rap_filter_defs("{", 1, &n) == NULL);

	struct rap_ids soft = { 0 }, hard = { 0 };
	const char *s = "{\"Unlocks\":[{\"ID\":5,\"When\":1},{\"ID\":101000001},{\"ID\":5}],\"HardcoreUnlocks\":[{\"ID\":6}]}";
	CHECK_EQ(rap_unlocks_read(s, strlen(s), &soft, &hard), 0);
	CHECK(soft.n == 1 && soft.v[0] == 5 && hard.n == 1 && hard.v[0] == 6);
	rap_ids_add(&soft, 9);
	t = rap_session_text(&soft, &hard, 77);
	CHECK_STR(t, "{\"Success\":true,\"HardcoreUnlocks\":[{\"ID\":6,\"When\":77}],\"Unlocks\":[{\"ID\":5,\"When\":77},{\"ID\":9,\"When\":77}],"
	             "\"ServerNow\":77}");
	free(t);
	t = rap_unlocks_text(&soft, &hard);
	CHECK_STR(t, "{\"Success\":true,\"UserUnlocks\":[5,9],\"HardcoreUnlocks\":[6]}");
	struct rap_ids soft2 = { 0 }, hard2 = { 0 };
	CHECK_EQ(rap_unlocks_read(t, strlen(t), &soft2, &hard2), 0); /* its own file read back */
	CHECK(soft2.n == 2 && soft2.v[1] == 9 && hard2.n == 1);
	free(t);
	rap_ids_free(&soft);
	rap_ids_free(&hard);
	rap_ids_free(&soft2);
	rap_ids_free(&hard2);
}

void test_raproxy_images(void)
{
	const char *m = "https://m.x";
	const char *b = "{\"a\":\"https:\\/\\/m.x\\/Badge\\/1.png\",\"b\":\"https://m.x/Images/2.png?v=1\",\"c\":\"see https://m.x/Badge/3.png\","
	                "\"d\":\"https://m.x/Badge/1.png\",\"e\":\"https://m.x/other/4.png\"}";
	char *t = rap_images_move(b, m, "http://127.0.0.1:8");
	CHECK_STR(t, "{\"a\":\"http://127.0.0.1:8\\/Badge\\/1.png\",\"b\":\"http://127.0.0.1:8/Images/2.png?v=1\","
	             "\"c\":\"see https://m.x/Badge/3.png\",\"d\":\"http://127.0.0.1:8/Badge/1.png\",\"e\":\"http://127.0.0.1:8/other/4.png\"}");
	free(t);
	char *p[8];
	const int n = rap_images_list(b, m, p, 8);
	CHECK_EQ(n, 2);
	CHECK_STR(p[0], "/Badge/1.png");
	CHECK_STR(p[1], "/Images/2.png");
	for (int i = 0; i < n; i++) free(p[i]);
	CHECK(rap_image_path_ok("/UserPic/Some_One-1.png"));
	static const char *const bad[] = { "/Badge/", "/Badge/../x", "/Badge/a/b", "/badge/1.png", "/etc/passwd", "/Badge/.x", "/Badge/a%2f" };
	for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) CHECK(!rap_image_path_ok(bad[i]));
	char e[40];
	rap_json_escape("a\"\\\n", e, sizeof e);
	CHECK_STR(e, "a\\\"\\\\\\u000a");
}
