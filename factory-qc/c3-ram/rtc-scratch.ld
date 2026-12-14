/* This diagnostic never sleeps. Keep IDF's timer and sleep bookkeeping in
   working SRAM so the production bootloader's RTC retention memory survives. */
SECTIONS {
    .qc_scratch : ALIGN(8) {
        *(.rtc.force_slow .rtc.force_slow.*)
        *(.rtc_timer_data_in_rtc_mem .rtc_timer_data_in_rtc_mem.*)
    } > dram0_0_seg
}
INSERT BEFORE .dram0.bss;
