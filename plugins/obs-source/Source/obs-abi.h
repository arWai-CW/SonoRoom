#pragma once

/*
 * Minimal libobs C ABI declarations for the SonoRoom OBS audio source.
 *
 * The struct layouts below match libobs OBS Studio 28.0 - 32.x byte-for-byte
 * up to the OBS 28 obs_source_info layout. libobs' obs_register_source_s()
 * rejects any size larger than its own struct, so keeping this layout at the
 * OBS 28 prefix lets one binary register on OBS 28 through 32+.
 *
 * Define SONOROOM_USE_OFFICIAL_OBS_HEADERS and provide OBS_HEADERS_DIR to
 * include the official OBS headers instead.
 */

#ifdef SONOROOM_USE_OFFICIAL_OBS_HEADERS
#include <obs-module.h>
#include <util/platform.h>
#else

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
#define SONOROOM_OBS_EXTERN_C extern "C"
#else
#define SONOROOM_OBS_EXTERN_C
#endif

#ifndef EXPORT
#if defined(_WIN32) || defined(_MSC_VER)
#define EXPORT __declspec(dllexport)
#else
#define EXPORT __attribute__((visibility("default")))
#endif
#endif

#ifdef __cplusplus
#define MODULE_EXPORT extern "C" EXPORT
#define MODULE_EXTERN extern "C"
#else
#define MODULE_EXPORT EXPORT
#define MODULE_EXTERN extern
#endif

typedef struct obs_module obs_module_t;
typedef struct obs_source obs_source_t;
typedef struct obs_data obs_data_t;
typedef struct obs_properties obs_properties_t;
typedef struct obs_property obs_property_t;
typedef struct text_lookup lookup_t;
typedef struct obs_missing_files obs_missing_files_t;
typedef struct gs_effect gs_effect_t;

struct obs_source_frame;
struct obs_audio_data;
struct obs_mouse_event;
struct obs_key_event;
struct obs_source_audio_mix;
struct audio_output_data;

typedef void (*obs_source_enum_proc_t)(obs_source_t *parent, obs_source_t *child, void *param);

enum obs_source_type {
	OBS_SOURCE_TYPE_INPUT = 0,
	OBS_SOURCE_TYPE_FILTER = 1,
	OBS_SOURCE_TYPE_TRANSITION = 2,
	OBS_SOURCE_TYPE_SCENE = 3,
};

enum speaker_layout {
	SPEAKERS_UNKNOWN = 0,
	SPEAKERS_MONO = 1,
	SPEAKERS_STEREO = 2,
	SPEAKERS_2POINT1 = 3,
	SPEAKERS_4POINT0 = 4,
	SPEAKERS_4POINT1 = 5,
	SPEAKERS_5POINT1 = 6,
	SPEAKERS_7POINT1 = 8,
};

enum audio_format {
	AUDIO_FORMAT_UNKNOWN = 0,
	AUDIO_FORMAT_U8BIT = 1,
	AUDIO_FORMAT_16BIT = 2,
	AUDIO_FORMAT_32BIT = 3,
	AUDIO_FORMAT_FLOAT = 4,
	AUDIO_FORMAT_U8BIT_PLANAR = 5,
	AUDIO_FORMAT_16BIT_PLANAR = 6,
	AUDIO_FORMAT_32BIT_PLANAR = 7,
	AUDIO_FORMAT_FLOAT_PLANAR = 8,
};

enum obs_text_type {
	OBS_TEXT_DEFAULT = 0,
	OBS_TEXT_PASSWORD = 1,
	OBS_TEXT_MULTILINE = 2,
	OBS_TEXT_INFO = 3,
};

enum obs_icon_type {
	OBS_ICON_TYPE_UNKNOWN = 0,
	OBS_ICON_TYPE_IMAGE = 1,
	OBS_ICON_TYPE_COLOR = 2,
	OBS_ICON_TYPE_SLIDESHOW = 3,
	OBS_ICON_TYPE_AUDIO_INPUT = 4,
	OBS_ICON_TYPE_AUDIO_OUTPUT = 5,
	OBS_ICON_TYPE_DESKTOP_CAPTURE = 6,
	OBS_ICON_TYPE_WINDOW_CAPTURE = 7,
	OBS_ICON_TYPE_GAME_CAPTURE = 8,
	OBS_ICON_TYPE_CAMERA = 9,
	OBS_ICON_TYPE_TEXT = 10,
	OBS_ICON_TYPE_MEDIA = 11,
	OBS_ICON_TYPE_BROWSER = 12,
	OBS_ICON_TYPE_CUSTOM = 13,
	OBS_ICON_TYPE_PROCESS_AUDIO_OUTPUT = 14,
};

enum obs_media_state {
	OBS_MEDIA_STATE_NONE = 0,
	OBS_MEDIA_STATE_PLAYING = 1,
	OBS_MEDIA_STATE_OPENING = 2,
	OBS_MEDIA_STATE_BUFFERING = 3,
	OBS_MEDIA_STATE_PAUSED = 4,
	OBS_MEDIA_STATE_STOPPED = 5,
	OBS_MEDIA_STATE_ENDED = 6,
	OBS_MEDIA_STATE_ERROR = 7,
};

enum gs_color_space {
	GS_CS_SRGB = 0,
	GS_CS_SRGB_16F = 1,
	GS_CS_709_EXTENDED = 2,
	GS_CS_709_SCRGB = 3,
};

#ifndef MAX_AV_PLANES
#define MAX_AV_PLANES 8
#endif

struct obs_source_audio {
	const uint8_t *data[MAX_AV_PLANES];
	uint32_t frames;

	enum speaker_layout speakers;
	enum audio_format format;
	uint32_t samples_per_sec;

	uint64_t timestamp;
};

struct obs_source_info {
	const char *id;
	enum obs_source_type type;
	uint32_t output_flags;
	const char *(*get_name)(void *type_data);
	void *(*create)(obs_data_t *settings, obs_source_t *source);
	void (*destroy)(void *data);
	uint32_t (*get_width)(void *data);
	uint32_t (*get_height)(void *data);
	void (*get_defaults)(obs_data_t *settings);
	obs_properties_t *(*get_properties)(void *data);
	void (*update)(void *data, obs_data_t *settings);
	void (*activate)(void *data);
	void (*deactivate)(void *data);
	void (*show)(void *data);
	void (*hide)(void *data);
	void (*video_tick)(void *data, float seconds);
	void (*video_render)(void *data, gs_effect_t *effect);
	struct obs_source_frame *(*filter_video)(void *data, struct obs_source_frame *frame);
	struct obs_audio_data *(*filter_audio)(void *data, struct obs_audio_data *audio);
	void (*enum_active_sources)(void *data, obs_source_enum_proc_t enum_callback, void *param);
	void (*save)(void *data, obs_data_t *settings);
	void (*load)(void *data, obs_data_t *settings);
	void (*mouse_click)(void *data, const struct obs_mouse_event *event, int32_t type, bool mouse_up,
			    uint32_t click_count);
	void (*mouse_move)(void *data, const struct obs_mouse_event *event, bool mouse_leave);
	void (*mouse_wheel)(void *data, const struct obs_mouse_event *event, int x_delta, int y_delta);
	void (*focus)(void *data, bool focus);
	void (*key_click)(void *data, const struct obs_key_event *event, bool key_up);
	void (*filter_remove)(void *data, obs_source_t *source);
	void *type_data;
	void (*free_type_data)(void *type_data);
	bool (*audio_render)(void *data, uint64_t *ts_out, struct obs_source_audio_mix *audio_output,
			     uint32_t mixers, size_t channels, size_t sample_rate);
	void (*enum_all_sources)(void *data, obs_source_enum_proc_t enum_callback, void *param);
	void (*transition_start)(void *data);
	void (*transition_stop)(void *data);
	void (*get_defaults2)(void *type_data, obs_data_t *settings);
	obs_properties_t *(*get_properties2)(void *data, void *type_data);
	bool (*audio_mix)(void *data, uint64_t *ts_out, struct audio_output_data *audio_output,
			  size_t channels, size_t sample_rate);
	enum obs_icon_type icon_type;
	void (*media_play_pause)(void *data, bool pause);
	void (*media_restart)(void *data);
	void (*media_stop)(void *data);
	void (*media_next)(void *data);
	void (*media_previous)(void *data);
	int64_t (*media_get_duration)(void *data);
	int64_t (*media_get_time)(void *data);
	void (*media_set_time)(void *data, int64_t miliseconds);
	enum obs_media_state (*media_get_state)(void *data);
	uint32_t version;
	const char *unversioned_id;
	obs_missing_files_t *(*missing_files)(void *data);
	enum gs_color_space (*video_get_color_space)(void *data, size_t count,
						     const enum gs_color_space *preferred_spaces);
};

#define OBS_SOURCE_VIDEO (1u << 0)
#define OBS_SOURCE_AUDIO (1u << 1)
#define OBS_SOURCE_DO_NOT_DUPLICATE (1u << 7)
#define OBS_SOURCE_CAP_DONT_SHOW_PROPERTIES (1u << 16)

/*
 * This module only uses 28.0 APIs. Reporting 28.0.0 keeps OBS 28-32+
 * module version checks satisfied.
 */
#ifndef LIBOBS_API_VER
#define LIBOBS_API_VER ((28u << 24) | (0u << 16) | 0u)
#endif

SONOROOM_OBS_EXTERN_C void obs_register_source_s(const struct obs_source_info *info, size_t size);
#define obs_register_source(info) obs_register_source_s((info), sizeof(struct obs_source_info))

SONOROOM_OBS_EXTERN_C void obs_source_output_audio(obs_source_t *source, const struct obs_source_audio *audio);
SONOROOM_OBS_EXTERN_C obs_properties_t *obs_properties_create(void);
SONOROOM_OBS_EXTERN_C obs_property_t *obs_properties_add_text(obs_properties_t *props, const char *name,
							      const char *description, enum obs_text_type type);
SONOROOM_OBS_EXTERN_C lookup_t *obs_module_load_locale(obs_module_t *module, const char *default_locale,
						       const char *locale);
SONOROOM_OBS_EXTERN_C uint64_t os_gettime_ns(void);
SONOROOM_OBS_EXTERN_C bool text_lookup_getstr(lookup_t *lookup, const char *lookup_val, const char **out);
SONOROOM_OBS_EXTERN_C void text_lookup_destroy(lookup_t *lookup);

#define OBS_DECLARE_MODULE()                                             \
	static obs_module_t *obs_module_pointer;                         \
	MODULE_EXPORT void obs_module_set_pointer(obs_module_t *module); \
	void obs_module_set_pointer(obs_module_t *module)                \
	{                                                                \
		obs_module_pointer = module;                             \
	}                                                                \
	obs_module_t *obs_current_module(void)                           \
	{                                                                \
		return obs_module_pointer;                               \
	}                                                                \
	MODULE_EXPORT uint32_t obs_module_ver(void);                     \
	uint32_t obs_module_ver(void)                                    \
	{                                                                \
		return LIBOBS_API_VER;                                   \
	}

MODULE_EXPORT bool obs_module_load(void);
MODULE_EXPORT void obs_module_set_locale(const char *locale);
MODULE_EXPORT void obs_module_free_locale(void);
MODULE_EXPORT bool obs_module_get_string(const char *lookup_string, const char **translated_string);
MODULE_EXTERN const char *obs_module_text(const char *lookup_string);
MODULE_EXTERN obs_module_t *obs_current_module(void);

#define OBS_MODULE_USE_DEFAULT_LOCALE(module_name, default_locale)                                        \
	lookup_t *obs_module_lookup = NULL;                                                               \
	const char *obs_module_text(const char *val)                                                      \
	{                                                                                                 \
		const char *out = val;                                                                    \
		text_lookup_getstr(obs_module_lookup, val, &out);                                         \
		return out;                                                                               \
	}                                                                                                 \
	bool obs_module_get_string(const char *val, const char **out)                                     \
	{                                                                                                 \
		return text_lookup_getstr(obs_module_lookup, val, out);                                   \
	}                                                                                                 \
	void obs_module_set_locale(const char *locale)                                                    \
	{                                                                                                 \
		if (obs_module_lookup)                                                                    \
			text_lookup_destroy(obs_module_lookup);                                           \
		obs_module_lookup = obs_module_load_locale(obs_current_module(), default_locale, locale); \
	}                                                                                                 \
	void obs_module_free_locale(void)                                                                 \
	{                                                                                                 \
		text_lookup_destroy(obs_module_lookup);                                                   \
		obs_module_lookup = NULL;                                                                 \
	}

#endif /* SONOROOM_USE_OFFICIAL_OBS_HEADERS */
