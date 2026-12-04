/* Host shim for the bare harness builds of cmd_pa220_web.c: the
 * K8 v27 /webterm/cmdlist endpoint enumerates the U-Boot command table
 * with ll_entry_start()/ll_entry_count() (device: include/
 * linker_lists.h, linker-section magic).  The host harness only needs
 * the tokens to compile; it never runs the enumeration. */
#ifndef PA220_HOST_LINKER_LISTS_H
#define PA220_HOST_LINKER_LISTS_H

#define ll_entry_declare(_type, _name, _list) _type _name
#define ll_entry_start(_type, _list) ((_type *)0)
#define ll_entry_stop(_type, _list) ((_type *)0)
#define ll_entry_count(_type, _list) \
	(ll_entry_start(_type, _list) == ll_entry_stop(_type, _list) ? \
	 0 : ((_type *)0 - ll_entry_start(_type, _list)))

#endif /* PA220_HOST_LINKER_LISTS_H */
