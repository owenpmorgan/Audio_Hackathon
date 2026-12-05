## diffvox_top_arty.xdc - Arty A7-35T (xc7a35ticsg324-1L) pins for diffvox_top, N_LEDS = 4.
## Pins from Digilent's Arty-A7-35-Master.xdc (github.com/Digilent/digilent-xdc).
## Port names are diffvox_top's; the board's own names are in the comments.

## 100 MHz board clock
set_property -dict { PACKAGE_PIN E3  IOSTANDARD LVCMOS33 } [get_ports CLK100MHZ]
create_clock -name sys_clk_pin -period 10.00 -waveform {0 5} [get_ports CLK100MHZ]

## The audio clock (MMCM output, 11.2896 MHz) is unrelated to the 100 MHz effects clock.
## i2s2_pmod crosses between them with toggle handshakes on held data.
set_clock_groups -asynchronous \
    -group [get_clocks sys_clk_pin] \
    -group [get_clocks -of_objects [get_pins u_mmcm/CLKOUT0]]

## RESET button (ck_rst, active low)
set_property -dict { PACKAGE_PIN C2  IOSTANDARD LVCMOS33 } [get_ports CPU_RESETN]
set_false_path -from [get_ports CPU_RESETN]

## UART: the Arty's micro-USB port (FT2232 USB-serial). Plug it into the Pi; it appears as /dev/ttyUSB1
## (ttyUSB0 is the JTAG half). The same cable powers the board.
set_property -dict { PACKAGE_PIN A9  IOSTANDARD LVCMOS33 } [get_ports UART_TXD_IN]    ;# uart_txd_in
set_property -dict { PACKAGE_PIN D10 IOSTANDARD LVCMOS33 } [get_ports UART_RXD_OUT]   ;# uart_rxd_out
## Alternative, wiring the Pi's GPIO UART straight to Pmod JB instead (3.3 V both sides):
##   JB1 E15 (PULLUP TRUE) <- Pi GPIO14/TXD pin 8;  JB2 E16 -> Pi GPIO15/RXD pin 10;  GND <-> Pi pin 6.
##   Then use /dev/serial0 on the Pi, with the serial console off and the PL011 UART on the GPIO pins.
set_false_path -from [get_ports UART_TXD_IN]
set_false_path -to   [get_ports UART_RXD_OUT]

## Pmod I2S2 on JA: top row = DAC (line out), bottom row = ADC (line in)
set_property -dict { PACKAGE_PIN G13 IOSTANDARD LVCMOS33 } [get_ports DA_MCLK]    ;# JA1  (ja[0])
set_property -dict { PACKAGE_PIN B11 IOSTANDARD LVCMOS33 } [get_ports DA_LRCK]    ;# JA2  (ja[1])
set_property -dict { PACKAGE_PIN A11 IOSTANDARD LVCMOS33 } [get_ports DA_SCLK]    ;# JA3  (ja[2])
set_property -dict { PACKAGE_PIN D12 IOSTANDARD LVCMOS33 } [get_ports DA_SDIN]    ;# JA4  (ja[3])
set_property -dict { PACKAGE_PIN D13 IOSTANDARD LVCMOS33 } [get_ports AD_MCLK]    ;# JA7  (ja[4])
set_property -dict { PACKAGE_PIN B18 IOSTANDARD LVCMOS33 } [get_ports AD_LRCK]    ;# JA8  (ja[5])
set_property -dict { PACKAGE_PIN A18 IOSTANDARD LVCMOS33 } [get_ports AD_SCLK]    ;# JA9  (ja[6])
set_property -dict { PACKAGE_PIN K16 IOSTANDARD LVCMOS33 } [get_ports AD_SDOUT]   ;# JA10 (ja[7])
set_false_path -to   [get_ports {DA_* AD_LRCK AD_SCLK AD_MCLK}]
set_false_path -from [get_ports AD_SDOUT]

## LEDs LD4-LD7: [2:0] good frames received, [3] audio clock locked
set_property -dict { PACKAGE_PIN H5  IOSTANDARD LVCMOS33 } [get_ports {LED[0]}]   ;# LD4
set_property -dict { PACKAGE_PIN J5  IOSTANDARD LVCMOS33 } [get_ports {LED[1]}]   ;# LD5
set_property -dict { PACKAGE_PIN T9  IOSTANDARD LVCMOS33 } [get_ports {LED[2]}]   ;# LD6
set_property -dict { PACKAGE_PIN T10 IOSTANDARD LVCMOS33 } [get_ports {LED[3]}]   ;# LD7

set_property CFGBVS VCCO [current_design]
set_property CONFIG_VOLTAGE 3.3 [current_design]

## Boot from the Arty's 16 MB Quad-SPI flash: 4-bit bus, faster clock, compressed bitstream
## (smaller and faster to load at power-up). synth/build.tcl also writes the .mcs flash image.
set_property BITSTREAM.CONFIG.SPI_BUSWIDTH 4 [current_design]
set_property BITSTREAM.CONFIG.CONFIGRATE 33 [current_design]
set_property BITSTREAM.GENERAL.COMPRESS TRUE [current_design]
set_property CONFIG_MODE SPIx4 [current_design]
