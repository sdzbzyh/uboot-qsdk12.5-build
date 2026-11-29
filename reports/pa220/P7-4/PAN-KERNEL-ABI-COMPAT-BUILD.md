# PA-220 PAN kernel bootinfo ABI compatibility build

- Branch: feature/pa220-ubootkit-web
- Source baseline: sdzbzyh/pa220-openwrt@801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8
- Integration commit: 499993419c636120a7ccb9965e51a3534b2175ae
- SDK release: octeon-sdk-5.1.0
- SDK download exit code: 0
- SDK checksum exit code: 0
- U-Boot build exit code: 0
- Image size: 1409608 bytes
- Image SHA-256: 3f6c4cf575d927b0c66037d43e3e9b03c47ccfbbb200c6cc3dc7f817eff158eb

The build serializes the PAN-OS 3.10.87 bootinfo copy with its 24-byte
extension at offsets 152..175, FDT address at 176, and extended coremask
at 184. The coremask is synthesized from the validated legacy mask.

Full output: PAN-KERNEL-ABI-COMPAT-BUILD.log
