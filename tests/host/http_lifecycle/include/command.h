#ifndef PA220_HOST_COMMAND_H
#define PA220_HOST_COMMAND_H
#include <linker_lists.h>
typedef struct cmd_tbl_s cmd_tbl_t;
struct cmd_tbl_s {
 const char *name;
 const char *usage;
 int (*cmd)(cmd_tbl_t *, int, int, char * const []);
};
#define CMD_RET_USAGE 2
#define CMD_RET_FAILURE 1
#define CMD_RET_SUCCESS 0
#endif
