/* Host shim for the bare harness builds of cmd_pa220_web.c: the
 * K8 v27 /webterm/cmdlist endpoint enumerates the U-Boot command table
 * with ll_entry_start()/ll_entry_count() (device: include/
 * linker_lists.h, linker-section magic).  The host harness only needs
 * the tokens to compile unless a test feeds a table (see below). */
#ifndef PA220_HOST_LINKER_LISTS_H
#define PA220_HOST_LINKER_LISTS_H

/* v28c: a test may pre-define ll_entry_start/ll_entry_count to feed
 * a fake command table (test_webterm_mac.c, /webterm/cmdlist). */
#define ll_entry_declare(_type, _name, _list) _type _name
#ifndef ll_entry_start
#define ll_entry_start(_type, _list) ((_type *)0)
#define ll_entry_stop(_type, _list) ((_type *)0)
#endif
#ifndef ll_entry_count
#define ll_entry_count(_type, _list) \
	(ll_entry_start(_type, _list) == ll_entry_stop(_type, _list) ? \
	 0 : ((_type *)0 - ll_entry_start(_type, _list)))
#endif

#endif /* PA220_HOST_LINKER_LISTS_H */
