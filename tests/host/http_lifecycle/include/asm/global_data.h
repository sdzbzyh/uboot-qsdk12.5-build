#ifndef PA220_HOST_GLOBAL_DATA_H
#define PA220_HOST_GLOBAL_DATA_H
#include <common.h>
struct bd_info { u64 bi_memstart; u64 bi_memsize; };

/* K8 v27: host shim of the Octeon EEPROM TLV types used by the
 * /mac/info + /mac/set endpoints (device: arch/mips/include/asm/
 * arch-octeon/octeon_eeprom_types.h, pulled in via asm/global_data.h).
 * Values mirror the pinned PA-220 tree so the command file compiles
 * against the same surface on the host. */
typedef struct {
	u16 type;
	u16 length;
	u8 minor_version;
	u8 major_version;
	u16 checksum;
} octeon_eeprom_header_t;

struct octeon_eeprom_mac_addr_v1 {
	octeon_eeprom_header_t header;
	u8 mac_addr_base[6];
	u8 count;
};
typedef struct octeon_eeprom_mac_addr_v1 octeon_eeprom_mac_addr_t;

#define EEPROM_MAC_ADDR_TYPE          4
#define OCTEON_EEPROM_MAC_ADDR_MAJOR_VER   1
#define OCTEON_EEPROM_MAC_ADDR_MINOR_VER   0
#define OCTEON_EEPROM_MAX_TUPLE_LENGTH   256
#ifndef CONFIG_SYS_DEF_EEPROM_ADDR
#define CONFIG_SYS_DEF_EEPROM_ADDR       0x57
#endif

struct arch_globals {
	octeon_eeprom_mac_addr_t mac_desc;
};

struct global_data { struct bd_info *bd; u64 cpu_clk; struct arch_globals arch; };
extern struct global_data *gd;
#define DECLARE_GLOBAL_DATA_PTR extern struct global_data *gd
#endif
