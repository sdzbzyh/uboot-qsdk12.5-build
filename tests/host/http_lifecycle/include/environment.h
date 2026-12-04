#ifndef PA220_HOST_ENVIRONMENT_H
#define PA220_HOST_ENVIRONMENT_H

/* Host-only shims for U-Boot's volatile environment API. */
char *pa220_host_getenv(const char *name);
int pa220_host_setenv(const char *name, const char *value);
char *pa220_host_getenv_default(const char *name);
int pa220_host_saveenv(void);
#define getenv pa220_host_getenv
#define setenv pa220_host_setenv
#define getenv_default pa220_host_getenv_default
#define saveenv pa220_host_saveenv

#endif
