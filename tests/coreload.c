/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Loads each core with the image's own loader and libraries, binds every symbol at once
 * (RTLD_NOW), and calls retro_api_version, retro_get_system_info, retro_init and
 * retro_deinit. Test only, see tests/load_cores_image.sh. */
#include <dlfcn.h>
#include <stdbool.h>
#include <stdio.h>

struct retro_system_info { const char *name, *version, *exts; bool need_fullpath, block_extract; };

static bool env_cb(unsigned cmd, void *data) { (void)cmd; (void)data; return false; }

int main(int argc, char **argv)
{
	int bad = 0;
	for (int i = 1; i < argc; i++) {
		void *h = dlopen(argv[i], RTLD_NOW | RTLD_LOCAL);
		if (!h) { printf("FAIL %s: %s\n", argv[i], dlerror()); bad++; continue; }
		unsigned (*api)(void) = (unsigned (*)(void))dlsym(h, "retro_api_version");
		void (*info)(struct retro_system_info *) = (void (*)(struct retro_system_info *))dlsym(h, "retro_get_system_info");
		void (*setenv_)(bool (*)(unsigned, void *)) = (void (*)(bool (*)(unsigned, void *)))dlsym(h, "retro_set_environment");
		void (*init)(void) = (void (*)(void))dlsym(h, "retro_init");
		void (*deinit)(void) = (void (*)(void))dlsym(h, "retro_deinit");
		if (!api || !info || !init || !deinit) { printf("FAIL %s: missing retro_ symbols\n", argv[i]); bad++; continue; }
		struct retro_system_info si = { 0 };
		info(&si);
		if (setenv_) setenv_(env_cb);
		init();
		deinit();
		printf("ok %s api=%u name=%s version=%s exts=%s\n", argv[i], api(), si.name, si.version, si.exts);
	}
	return bad != 0;
}
