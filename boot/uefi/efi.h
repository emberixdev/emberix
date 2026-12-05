/* SPDX-License-Identifier: Apache-2.0 */
/* Minimal UEFI 2.x definitions: only what the Emberix loader uses. Slot order in
 * the service tables follows the UEFI specification exactly; do not reorder. */
#ifndef EFI_H
#define EFI_H

#include <stdint.h>
#include <stddef.h>

#define EFIAPI __attribute__((ms_abi))

typedef uint64_t efi_status_t;
typedef void *efi_handle_t;
typedef uint16_t char16_t_;
typedef uint64_t efi_uintn_t;

#define EFI_ERR(x) (0x8000000000000000ULL | (x))
#define EFI_SUCCESS 0
#define EFI_LOAD_ERROR EFI_ERR(1)
#define EFI_INVALID_PARAMETER EFI_ERR(2)
#define EFI_UNSUPPORTED EFI_ERR(3)
#define EFI_BUFFER_TOO_SMALL EFI_ERR(5)
#define EFI_NOT_FOUND EFI_ERR(14)
#define EFI_ERROR(s) ((s) >> 63)

typedef struct { uint32_t d1; uint16_t d2, d3; uint8_t d4[8]; } efi_guid_t;

typedef struct {
	uint64_t signature;
	uint32_t revision, header_size, crc32, reserved;
} efi_table_header_t;

/* ---- text output ---- */
typedef struct efi_text_out efi_text_out_t;
struct efi_text_out {
	void *reset;
	efi_status_t (EFIAPI *output_string)(efi_text_out_t *, const char16_t_ *);
	void *test_string, *query_mode, *set_mode;
	efi_status_t (EFIAPI *set_attribute)(efi_text_out_t *, uint64_t);
	efi_status_t (EFIAPI *clear_screen)(efi_text_out_t *);
	void *set_cursor_position, *enable_cursor, *mode;
};

/* ---- boot services ---- */
typedef enum { AllocateAnyPages, AllocateMaxAddress, AllocateAddress } efi_alloc_type_t;
enum { EfiReservedMemoryType, EfiLoaderCode, EfiLoaderData, EfiBootServicesCode,
       EfiBootServicesData, EfiRuntimeServicesCode, EfiRuntimeServicesData,
       EfiConventionalMemory };

typedef struct efi_boot_services {
	efi_table_header_t hdr;
	void *raise_tpl, *restore_tpl;
	efi_status_t (EFIAPI *allocate_pages)(efi_alloc_type_t, int, efi_uintn_t, uint64_t *);
	efi_status_t (EFIAPI *free_pages)(uint64_t, efi_uintn_t);
	efi_status_t (EFIAPI *get_memory_map)(efi_uintn_t *, void *, efi_uintn_t *, efi_uintn_t *, uint32_t *);
	efi_status_t (EFIAPI *allocate_pool)(int, efi_uintn_t, void **);
	efi_status_t (EFIAPI *free_pool)(void *);
	void *create_event, *set_timer, *wait_for_event, *signal_event, *close_event, *check_event;
	void *install_protocol_interface, *reinstall_protocol_interface, *uninstall_protocol_interface;
	efi_status_t (EFIAPI *handle_protocol)(efi_handle_t, const efi_guid_t *, void **);
	void *reserved, *register_protocol_notify, *locate_handle, *locate_device_path,
	     *install_configuration_table;
	void *load_image, *start_image, *exit, *unload_image;
	efi_status_t (EFIAPI *exit_boot_services)(efi_handle_t, efi_uintn_t);
	void *get_next_monotonic_count;
	efi_status_t (EFIAPI *stall)(efi_uintn_t);
	efi_status_t (EFIAPI *set_watchdog_timer)(efi_uintn_t, uint64_t, efi_uintn_t, const char16_t_ *);
	void *connect_controller, *disconnect_controller;
	void *open_protocol, *close_protocol, *open_protocol_information;
	void *protocols_per_handle, *locate_handle_buffer;
	efi_status_t (EFIAPI *locate_protocol)(const efi_guid_t *, void *, void **);
	void *install_multiple_protocol_interfaces, *uninstall_multiple_protocol_interfaces;
	void *calculate_crc32, *copy_mem, *set_mem, *create_event_ex;
} efi_boot_services_t;

typedef struct {
	efi_guid_t guid;
	void *table;
} efi_config_table_t;

typedef struct {
	efi_table_header_t hdr;
	char16_t_ *firmware_vendor;
	uint32_t firmware_revision;
	efi_handle_t console_in_handle;
	void *con_in;
	efi_handle_t console_out_handle;
	efi_text_out_t *con_out;
	efi_handle_t std_err_handle;
	efi_text_out_t *std_err;
	void *runtime_services;
	efi_boot_services_t *boot_services;
	efi_uintn_t number_of_table_entries;
	efi_config_table_t *configuration_table;
} efi_system_table_t;

/* ---- loaded image ---- */
typedef struct {
	uint32_t revision;
	efi_handle_t parent_handle;
	efi_system_table_t *system_table;
	efi_handle_t device_handle;
} efi_loaded_image_t;   /* only the leading fields we read */

/* ---- file system ---- */
typedef struct efi_file efi_file_t;
struct efi_file {
	uint64_t revision;
	efi_status_t (EFIAPI *open)(efi_file_t *, efi_file_t **, const char16_t_ *, uint64_t, uint64_t);
	efi_status_t (EFIAPI *close)(efi_file_t *);
	void *delete_;
	efi_status_t (EFIAPI *read)(efi_file_t *, efi_uintn_t *, void *);
	void *write, *get_position, *set_position;
	efi_status_t (EFIAPI *get_info)(efi_file_t *, const efi_guid_t *, efi_uintn_t *, void *);
};
#define EFI_FILE_MODE_READ 1ULL

typedef struct efi_sfs efi_sfs_t;
struct efi_sfs {
	uint64_t revision;
	efi_status_t (EFIAPI *open_volume)(efi_sfs_t *, efi_file_t **);
};

typedef struct {
	uint64_t size, file_size, physical_size;
	uint8_t create_time[16], last_access[16], modification[16];
	uint64_t attribute;
	char16_t_ file_name[1];
} efi_file_info_t;

/* ---- graphics output ---- */
typedef struct { uint32_t red, green, blue, reserved; } efi_pixel_bitmask_t;
typedef struct {
	uint32_t version, horizontal, vertical;
	uint32_t pixel_format;   /* 0 RGBR, 1 BGRR, 2 bitmask, 3 blt-only */
	efi_pixel_bitmask_t mask;
	uint32_t pixels_per_scan_line;
} efi_gop_mode_info_t;
typedef struct {
	uint32_t max_mode, mode;
	efi_gop_mode_info_t *info;
	efi_uintn_t info_size;
	uint64_t fb_base;
	efi_uintn_t fb_size;
} efi_gop_mode_t;
typedef struct efi_gop efi_gop_t;
struct efi_gop {
	efi_status_t (EFIAPI *query_mode)(efi_gop_t *, uint32_t, efi_uintn_t *, efi_gop_mode_info_t **);
	efi_status_t (EFIAPI *set_mode)(efi_gop_t *, uint32_t);
	void *blt;
	efi_gop_mode_t *mode;
};

/* ---- GUIDs ---- */
#define EFI_GUID_LOADED_IMAGE { 0x5B1B31A1, 0x9562, 0x11D2, { 0x8E,0x3F,0x00,0xA0,0xC9,0x69,0x72,0x3B } }
#define EFI_GUID_SFS          { 0x964E5B22, 0x6459, 0x11D2, { 0x8E,0x39,0x00,0xA0,0xC9,0x69,0x72,0x3B } }
#define EFI_GUID_FILE_INFO    { 0x09576E92, 0x6D3F, 0x11D2, { 0x8E,0x39,0x00,0xA0,0xC9,0x69,0x72,0x3B } }
#define EFI_GUID_GOP          { 0x9042A9DE, 0x23DC, 0x4A38, { 0x96,0xFB,0x7A,0xDE,0xD0,0x80,0x51,0x6A } }
#define EFI_GUID_ACPI20       { 0x8868E871, 0xE4F1, 0x11D3, { 0xBC,0x22,0x00,0x80,0xC7,0x3C,0x88,0x81 } }
#define EFI_GUID_ACPI10       { 0xEB9D2D30, 0x2D88, 0x11D3, { 0x9A,0x16,0x00,0x90,0x27,0x3F,0xC1,0x4D } }
#define EFI_GUID_SMBIOS       { 0xEB9D2D31, 0x2D88, 0x11D3, { 0x9A,0x16,0x00,0x90,0x27,0x3F,0xC1,0x4D } }
#define EFI_GUID_SMBIOS3      { 0xF2FD1544, 0x9794, 0x4A2C, { 0x99,0x2E,0xE5,0xBB,0xCF,0x20,0xE3,0x94 } }

#endif
