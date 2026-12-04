#include "nrf.h"

volatile uint32_t ms_ticks;
NRF_RADIO_Type stub_radio;
NRF_TIMER_Type stub_timer1, stub_timer2, stub_timer3;
NRF_PPI_Type stub_ppi;
NRF_CLOCK_Type stub_clock;
NRF_FICR_Type stub_ficr;
NRF_NVMC_Type stub_nvmc;
