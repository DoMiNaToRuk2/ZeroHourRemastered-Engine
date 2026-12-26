// Linux has no RTS.RC resources, so the Brutal skirmish scripts are placed in the read-only data of the executable.
__asm__(
	".pushsection .rodata\n"
	".balign 16\n"
	".globl zhrBrutalScriptsBegin\n"
	"zhrBrutalScriptsBegin:\n"
	".incbin \"" ZHR_BRUTAL_SCB_PATH "\"\n"
	".globl zhrBrutalScriptsEnd\n"
	"zhrBrutalScriptsEnd:\n"
	".byte 0\n"
	".popsection\n"
);
