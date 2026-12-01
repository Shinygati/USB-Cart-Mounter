ENTRY(_start)

SECTIONS {
	PROVIDE(__ipl_start = LDR_LOAD_ADDR);
	. = __ipl_start;
	.text : {
		*(.text._start);
		KEEP(*(._boot_cfg));
		KEEP(*(._ipl_version));
		KEEP(*(._octopus));
		*(.text*);
	}
	.data : {
		*(.data*);
		*(.rodata*);
		__ucart_payload_00_begin = .;
		*(._payload_00);
		__ucart_payload_00_end = .;
		*(._payload_01);
		__ucart_payload_01_end = .;

		/*
		 * To mitigate bad injectors/chainloaders,
		 * miss-align binary size to account for version info.
		 * !If version text is not appended, then use ". = ALIGN(4)"!
		 */
		 data_end_ua = .;
		 . = ((data_end_ua + 0x6 + 4 - 1) & ~(4 - 1)) - 6;
	}
	__ldr_end = .;
	. = ALIGN(0x10);
	__ipl_end = .;
}
		ASSERT(__ucart_payload_00_end > __ucart_payload_00_begin, "Missing payload_00 section: use upstream bin2c attributes")
		ASSERT(__ucart_payload_01_end > __ucart_payload_00_end, "Missing payload_01 section: use upstream bin2c attributes")
