/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PaperPlane menu: the few DRM mode-setting structures and ioctls the KMS fallback uses.
 * Written from the kernel's userspace ABI (include/uapi/drm/, Linux 4.4),
 * because the build environment has no libdrm headers and the menu links no libdrm. */
#ifndef PP_DRM_ABI_H
#define PP_DRM_ABI_H

#include <stdint.h>
#include <sys/ioctl.h>

struct drm_mode_card_res {
	uint64_t fb_id_ptr, crtc_id_ptr, connector_id_ptr, encoder_id_ptr;
	uint32_t count_fbs, count_crtcs, count_connectors, count_encoders;
	uint32_t min_width, max_width, min_height, max_height;
};

struct drm_mode_modeinfo {
	uint32_t clock;
	uint16_t hdisplay, hsync_start, hsync_end, htotal, hskew;
	uint16_t vdisplay, vsync_start, vsync_end, vtotal, vscan;
	uint32_t vrefresh, flags, type;
	char name[32];
};

struct drm_mode_get_connector {
	uint64_t encoders_ptr, modes_ptr, props_ptr, prop_values_ptr;
	uint32_t count_modes, count_props, count_encoders;
	uint32_t encoder_id, connector_id, connector_type, connector_type_id;
	uint32_t connection, mm_width, mm_height, subpixel, pad;
};

struct drm_mode_get_encoder {
	uint32_t encoder_id, encoder_type, crtc_id, possible_crtcs, possible_clones;
};

struct drm_mode_crtc {
	uint64_t set_connectors_ptr;
	uint32_t count_connectors, crtc_id, fb_id, x, y, gamma_size, mode_valid;
	struct drm_mode_modeinfo mode;
};

struct drm_mode_create_dumb {
	uint32_t height, width, bpp, flags, handle, pitch;
	uint64_t size;
};

struct drm_mode_map_dumb {
	uint32_t handle, pad;
	uint64_t offset;
};

struct drm_mode_destroy_dumb {
	uint32_t handle;
};

struct drm_mode_fb_cmd {
	uint32_t fb_id, width, height, pitch, bpp, depth, handle;
};

/* The driver's name, for a platform that picks its card by it (PP_KMS_DRIVER). Linux 7.2
 * include/uapi/drm/drm.h:121-131 and 1082; __kernel_size_t is unsigned long. */
struct drm_version {
	int version_major, version_minor, version_patchlevel;
	unsigned long name_len;
	char *name;
	unsigned long date_len;
	char *date;
	unsigned long desc_len;
	char *desc;
};

/* The vertical blank wait (vsync.c): include/uapi/drm/drm.h:462-499 and 763 of Linux 4.4, the same in 7.2 (Source
 * verified). */
#define PP_DRM_VBLANK_ABSOLUTE   0x0u
#define PP_DRM_VBLANK_RELATIVE   0x1u
#define PP_DRM_VBLANK_HIGH_CRTC_SHIFT 1
#define PP_DRM_VBLANK_HIGH_CRTC_MASK  0x3eu
struct drm_wait_vblank_request {
	unsigned int type, sequence;
	unsigned long signal;
};
struct drm_wait_vblank_reply {
	unsigned int type, sequence;
	long tval_sec, tval_usec;
};
union drm_wait_vblank {
	struct drm_wait_vblank_request request;
	struct drm_wait_vblank_reply reply;
};

/* Connector properties, for "panel orientation" (Linux 7.2 include/uapi/drm/drm_mode.h). */
#define PP_DRM_PROP_NAME_LEN      32
#define PP_DRM_MODE_OBJECT_CONNECTOR 0xc0c0c0c0u
struct drm_mode_obj_get_properties {
	uint64_t props_ptr, prop_values_ptr;
	uint32_t count_props, obj_id, obj_type;
};
struct drm_mode_property_enum {
	uint64_t value;
	char name[PP_DRM_PROP_NAME_LEN];
};
struct drm_mode_get_property {
	uint64_t values_ptr, enum_blob_ptr;
	uint32_t prop_id, flags;
	char name[PP_DRM_PROP_NAME_LEN];
	uint32_t count_values, count_enum_blobs;
};

/* Planes (Linux 7.2 include/uapi/drm/drm_mode.h; the same in 4.4): the menu's picture over a paused game (display.h
 * pp_display_cover) and the test boots' probe. */
#define PP_DRM_MODE_OBJECT_PLANE 0xeeeeeeeeu
#define PP_DRM_CLIENT_CAP_UNIVERSAL_PLANES 2
#define PP_DRM_PLANE_OVERLAY 0 /* the "type" property's value */
struct drm_set_client_cap { uint64_t capability, value; };
struct drm_mode_get_plane_res { uint64_t plane_id_ptr; uint32_t count_planes; };
struct drm_mode_get_plane {
	uint32_t plane_id, crtc_id, fb_id, possible_crtcs, gamma_size, count_format_types;
	uint64_t format_type_ptr;
};
struct drm_mode_set_plane {
	uint32_t plane_id, crtc_id, fb_id, flags;
	int32_t crtc_x, crtc_y;
	uint32_t crtc_w, crtc_h, src_x, src_y, src_h, src_w; /* 16.16; h before w, as the kernel's */
};
struct drm_mode_obj_set_property { uint64_t value; uint32_t prop_id, obj_id, obj_type; };
/* A framebuffer read back (Linux 5.7 on): root gets its buffers' handles. */
struct drm_mode_fb_cmd2 {
	uint32_t fb_id, width, height, pixel_format, flags, handles[4], pitches[4], offsets[4];
	uint64_t modifier[4];
};
struct drm_gem_close { uint32_t handle, pad; };
#define PP_FOURCC(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)

#define DRM_IOCTL_GEM_CLOSE         _IOW('d', 0x09, struct drm_gem_close)
#define DRM_IOCTL_SET_CLIENT_CAP    _IOW('d', 0x0d, struct drm_set_client_cap)
#define DRM_IOCTL_MODE_GETPLANERESOURCES _IOWR('d', 0xB5, struct drm_mode_get_plane_res)
#define DRM_IOCTL_MODE_GETPLANE     _IOWR('d', 0xB6, struct drm_mode_get_plane)
#define DRM_IOCTL_MODE_SETPLANE     _IOWR('d', 0xB7, struct drm_mode_set_plane)
#define DRM_IOCTL_MODE_OBJ_SETPROPERTY _IOWR('d', 0xBA, struct drm_mode_obj_set_property)
#define DRM_IOCTL_MODE_GETFB2       _IOWR('d', 0xCE, struct drm_mode_fb_cmd2)
#define DRM_IOCTL_VERSION           _IOWR('d', 0x00, struct drm_version)
#define DRM_IOCTL_WAIT_VBLANK       _IOWR('d', 0x3a, union drm_wait_vblank)
#define DRM_IOCTL_SET_MASTER        _IO('d', 0x1e)
#define DRM_IOCTL_DROP_MASTER       _IO('d', 0x1f)
#define DRM_IOCTL_MODE_GETCRTC      _IOWR('d', 0xA1, struct drm_mode_crtc)
#define DRM_MODE_TYPE_PREFERRED     (1 << 3)
#define DRM_IOCTL_MODE_GETRESOURCES _IOWR('d', 0xA0, struct drm_mode_card_res)
#define DRM_IOCTL_MODE_SETCRTC      _IOWR('d', 0xA2, struct drm_mode_crtc)
#define DRM_IOCTL_MODE_GETENCODER   _IOWR('d', 0xA6, struct drm_mode_get_encoder)
#define DRM_IOCTL_MODE_GETCONNECTOR _IOWR('d', 0xA7, struct drm_mode_get_connector)
#define DRM_IOCTL_MODE_ADDFB        _IOWR('d', 0xAE, struct drm_mode_fb_cmd)
#define DRM_IOCTL_MODE_RMFB         _IOWR('d', 0xAF, unsigned int)
#define DRM_IOCTL_MODE_CREATE_DUMB  _IOWR('d', 0xB2, struct drm_mode_create_dumb)
#define DRM_IOCTL_MODE_MAP_DUMB     _IOWR('d', 0xB3, struct drm_mode_map_dumb)
#define DRM_IOCTL_MODE_DESTROY_DUMB _IOWR('d', 0xB4, struct drm_mode_destroy_dumb)
#define DRM_IOCTL_MODE_GETPROPERTY  _IOWR('d', 0xAA, struct drm_mode_get_property)
#define DRM_IOCTL_MODE_OBJ_GETPROPERTIES _IOWR('d', 0xB9, struct drm_mode_obj_get_properties)

#endif
