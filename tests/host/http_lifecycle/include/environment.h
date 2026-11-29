#ifndef PA220_HOST_ENVIRONMENT_H
#define PA220_HOST_ENVIRONMENT_H

/* Host-only shim for U-Boot's two-argument volatile setenv API. */
static inline int pa220_host_setenv(const char *name, const char *value)
{
	(void)name;
	(void)value;
	return 0;
}
#define setenv pa220_host_setenv

#endif
