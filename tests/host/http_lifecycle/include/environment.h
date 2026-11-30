#ifndef PA220_HOST_ENVIRONMENT_H
#define PA220_HOST_ENVIRONMENT_H

/* Host-only shims for U-Boot's volatile environment API. */
char *pa220_host_getenv(const char *name);
int pa220_host_setenv(const char *name, const char *value);
#define getenv pa220_host_getenv
#define setenv pa220_host_setenv

#endif
