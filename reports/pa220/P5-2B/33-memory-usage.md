# P5-2B fixed memory accounting
- Maximum caller-owned HTTP TX buffer: 2304 bytes.
- Handler body workspace: 2112 bytes, fixed-size stack array.
- Response header workspace: 192 bytes, fixed-size stack array in the response builder.
- Target compiler stack-usage reports are generated from the current source in this workflow. Use the archived .su records for the actual frame sizes and nested call-path calculation; the historical P5-2B 1712-byte figure does not apply to this expanded dashboard buffer.
- U-Boot snapshot structure: 184 bytes on the target ABI, measured by a target ELF symbol.
- No writable global response cache and no heap allocator dependency; all request/response storage is caller-owned or fixed-size stack storage.
- Compiler stack-usage reports are archived as 33-http_handler-stack-usage.su and 34-http_handler_uboot-stack-usage.su.
