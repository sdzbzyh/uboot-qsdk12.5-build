#ifndef PA220_HOST_COMMAND_H
#define PA220_HOST_COMMAND_H
#include <linker_lists.h>
typedef struct cmd_tbl_s cmd_tbl_t;
struct cmd_tbl_s {
 const char *name;
 int (*cmd)(cmd_tbl_t *, int, int, char * const []);
 const char *usage;
};
#define CMD_RET_USAGE 2
#define CMD_RET_FAILURE 1
#define CMD_RET_SUCCESS 0
/* v34: pa220boot registers a command in the bare harness builds. */
#define U_BOOT_CMD(_name, _maxargs, _rep, _cmd, _usage, _help) \
 cmd_tbl_t pa220_host_cmd_##_name = { #_name, _cmd, _usage }
#endif
