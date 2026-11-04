if not get_option('backend-sdm')
	subdir_done()
endif

srcs_drm = [
	'sdm.c',
	'fb.c',
	'modes.c',
	'kms.c',
	'state-propose.c',
	'screen-capture.c',
	'sdm-service/sdm_display_buffer_allocator.cpp',
	'sdm-service/sdm_display_buffer_allocator.h',
	'sdm-service/sdm_display_buffer_sync_handler.cpp',
	'sdm-service/sdm_display_buffer_sync_handler.h',
	'sdm-service/sdm_display_tonemapper.cpp',
	'sdm-service/sdm_display_tonemapper.h',
	'sdm-service/sdm_display_connect.cpp',
	'sdm-service/sdm_display_connect.h',
	'sdm-service/sdm_display.cpp',
	'sdm-service/sdm_display.h',
	'sdm-service/sdm_display_debugger.cpp',
	'sdm-service/sdm_display_debugger.h',
	'sdm-service/sdm_display_socket_handler.cpp',
	'sdm-service/sdm_display_socket_handler.h',
	'sdm-service/uevent.c',
	'sdm-service/uevent.h',
	'sdm-service/sdm_display_color_manager.cpp',
	'sdm-service/sdm_display_color_manager.h',
	'sdm-service/sdm_display_qdcm_session.cpp',
	'sdm-service/sdm_display_qdcm_session.h',
	linux_dmabuf_unstable_v1_protocol_c,
	linux_dmabuf_unstable_v1_server_protocol_h,
	gbm_buffer_backend_protocol_c,
	gbm_buffer_backend_server_protocol_h,
	presentation_time_server_protocol_h,
	screen_capture_protocol_c,
	screen_capture_server_protocol_h,
]

config_h.set('BUILD_SDM_COMPOSITOR', '1')

deps_drm = [
	dep_libm,
	dep_libdl,
	dep_libshared,
	dep_libweston_private,
	dep_session_helper,
	dep_libdrm,
	dep_libinput_backend,
	dep_libsdmcore,
	dep_libsdmutils,
	dep_libsdmdal,
	dep_libdrmutils,
	dep_libqservice,
	dep_libcutils,
	dep_log,
	dependency('libudev', version: '>= 136'),
]

if dep_libgputonemapper.found()
	deps_drm += dep_libgputonemapper
endif

if get_option('renderer-gl')
	if not dep_gbm.found()
		error('sdm-backend with GL renderer requires gbm which was not found. Or, you can use \'-Drenderer-gl=false\'.')
	endif
	deps_drm += dep_gbm
	srcs_drm += 'sdm-gbm.c'
	config_h.set('BUILD_DRM_GBM', '1')
endif

if get_option('disable-power-key')
	config_h.set('DISABLE_POWER_KEY', '1')
endif

plugin_drm = shared_library(
	'sdm-backend',
	srcs_drm,
	include_directories: common_inc,
	c_args : ['-Wall'],
	cpp_args : ['-Wall', '-std=c++17'],
	dependencies: deps_drm,
	name_prefix: '',
	install: true,
	install_dir: dir_module_libweston
)
env_modmap += 'sdm-backend.so=@0@;'.format(plugin_drm.full_path())
