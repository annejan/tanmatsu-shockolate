idf_component_register(
	SRCS
		"src/badge_hid_host.c"
		"src/badge_hid_drivers.c"
	INCLUDE_DIRS
		"include"
	REQUIRES
		usb
		badge-bsp
		usb_host_hid
		hid-host
)

# The game reads the mouse from badge_hid_take_state() (main/usb_mouse.c), not from
# the BSP's navigation events (see src/badge_hid_host.c).
target_compile_definitions(${COMPONENT_LIB} PRIVATE BADGE_HID_NO_NAVIGATION)
