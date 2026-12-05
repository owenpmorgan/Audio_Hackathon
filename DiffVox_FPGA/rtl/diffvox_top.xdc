## diffvox_top.xdc - Nexys A7-100T pins for diffvox_top (from the Digilent master XDC).

## 100 MHz board clock
set_property -dict { PACKAGE_PIN E3  IOSTANDARD LVCMOS33 } [get_ports CLK100MHZ]
create_clock -name sys_clk_pin -period 10.00 -waveform {0 5} [get_ports CLK100MHZ]

## The audio clock (MMCM output, 11.2896 MHz) is unrelated to the 100 MHz effects clock.
## i2s2_pmod crosses between them with toggle handshakes on held data, so no timing paths
## between the two are real.
set_clock_groups -asynchronous \
    -group [get_clocks sys_clk_pin] \
    -group [get_clocks -of_objects [get_pins u_mmcm/CLKOUT0]]

## Reset button (active low)
set_property -dict { PACKAGE_PIN C12 IOSTANDARD LVCMOS33 } [get_ports CPU_RESETN]
set_false_path -from [get_ports CPU_RESETN]

## USB-UART (FT2232): coefficients in, ACK/NAK out
set_property -dict { PACKAGE_PIN C4  IOSTANDARD LVCMOS33 } [get_ports UART_TXD_IN]
set_property -dict { PACKAGE_PIN D4  IOSTANDARD LVCMOS33 } [get_ports UART_RXD_OUT]
set_false_path -from [get_ports UART_TXD_IN]
set_false_path -to   [get_ports UART_RXD_OUT]

## Pmod I2S2 on JA: top row = DAC (line out), bottom row = ADC (line in)
set_property -dict { PACKAGE_PIN C17 IOSTANDARD LVCMOS33 } [get_ports DA_MCLK]
set_property -dict { PACKAGE_PIN D18 IOSTANDARD LVCMOS33 } [get_ports DA_LRCK]
set_property -dict { PACKAGE_PIN E18 IOSTANDARD LVCMOS33 } [get_ports DA_SCLK]
set_property -dict { PACKAGE_PIN G17 IOSTANDARD LVCMOS33 } [get_ports DA_SDIN]
set_property -dict { PACKAGE_PIN D17 IOSTANDARD LVCMOS33 } [get_ports AD_MCLK]
set_property -dict { PACKAGE_PIN E17 IOSTANDARD LVCMOS33 } [get_ports AD_LRCK]
set_property -dict { PACKAGE_PIN F18 IOSTANDARD LVCMOS33 } [get_ports AD_SCLK]
set_property -dict { PACKAGE_PIN G18 IOSTANDARD LVCMOS33 } [get_ports AD_SDOUT]
## SCLK is only 2.8 MHz and all I2S outputs come from registers in the same clock, so the
## pin timing has huge margin; don't make the tools work for it.
set_false_path -to   [get_ports {DA_* AD_LRCK AD_SCLK AD_MCLK}]
set_false_path -from [get_ports AD_SDOUT]

## LEDs: [7:0] good frames received, [15] audio clock locked
set_property -dict { PACKAGE_PIN H17 IOSTANDARD LVCMOS33 } [get_ports {LED[0]}]
set_property -dict { PACKAGE_PIN K15 IOSTANDARD LVCMOS33 } [get_ports {LED[1]}]
set_property -dict { PACKAGE_PIN J13 IOSTANDARD LVCMOS33 } [get_ports {LED[2]}]
set_property -dict { PACKAGE_PIN N14 IOSTANDARD LVCMOS33 } [get_ports {LED[3]}]
set_property -dict { PACKAGE_PIN R18 IOSTANDARD LVCMOS33 } [get_ports {LED[4]}]
set_property -dict { PACKAGE_PIN V17 IOSTANDARD LVCMOS33 } [get_ports {LED[5]}]
set_property -dict { PACKAGE_PIN U17 IOSTANDARD LVCMOS33 } [get_ports {LED[6]}]
set_property -dict { PACKAGE_PIN U16 IOSTANDARD LVCMOS33 } [get_ports {LED[7]}]
set_property -dict { PACKAGE_PIN V16 IOSTANDARD LVCMOS33 } [get_ports {LED[8]}]
set_property -dict { PACKAGE_PIN T15 IOSTANDARD LVCMOS33 } [get_ports {LED[9]}]
set_property -dict { PACKAGE_PIN U14 IOSTANDARD LVCMOS33 } [get_ports {LED[10]}]
set_property -dict { PACKAGE_PIN T16 IOSTANDARD LVCMOS33 } [get_ports {LED[11]}]
set_property -dict { PACKAGE_PIN V15 IOSTANDARD LVCMOS33 } [get_ports {LED[12]}]
set_property -dict { PACKAGE_PIN V14 IOSTANDARD LVCMOS33 } [get_ports {LED[13]}]
set_property -dict { PACKAGE_PIN V12 IOSTANDARD LVCMOS33 } [get_ports {LED[14]}]
set_property -dict { PACKAGE_PIN V11 IOSTANDARD LVCMOS33 } [get_ports {LED[15]}]

set_property CFGBVS VCCO [current_design]
set_property CONFIG_VOLTAGE 3.3 [current_design]
