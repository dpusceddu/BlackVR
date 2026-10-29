# Vendored SDK

The SDK is based on TGP482/XboxXBERecomp at `91146ff6e2a218b19c1109dc665d06020472ab57`, with Linux platform support from datfooldive/BLACK-XBERecomp-Linux commit `40938578cfc9e3a2869e1a8636115de53e00351a` and its shaderc-link fix `3665e35cc28348c6005dce3da6a00c4ca3917758`.

Linux changes were merged against their SDK base `1bb872b181c40de83ca2f69d9cd45b442a362d1d` so the newer upstream kernel, compiler, graphics and texture APIs remain present. Local changes support Linux refresh pacing, the external-pacing callback, and portable shader infinity literals. Keep this SDK in the repository; CMake should use this copy for reproducible builds.
