// Pin math symbols to the oldest aarch64 glibc (2.17) so the core loads on old cabinet firmware.
#if defined(__aarch64__) && defined(__linux__)
__asm__(".symver expf,expf@GLIBC_2.17");
__asm__(".symver powf,powf@GLIBC_2.17");
__asm__(".symver logf,logf@GLIBC_2.17");
__asm__(".symver exp2f,exp2f@GLIBC_2.17");
__asm__(".symver log2f,log2f@GLIBC_2.17");
#endif
