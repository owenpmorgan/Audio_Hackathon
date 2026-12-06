## Arty A7-35T (xc7a35ticsg324-1L) + Pmod I2S2 on header JA

set_property -dict {PACKAGE_PIN E3  IOSTANDARD LVCMOS33} [get_ports CLK100MHZ]
## The 100 MHz input clock is constrained by the clk_wiz XDC inside audio_bd (CLKIN1 period).

set_property -dict {PACKAGE_PIN C2  IOSTANDARD LVCMOS33} [get_ports ck_rst]

set_property -dict {PACKAGE_PIN H5  IOSTANDARD LVCMOS33} [get_ports {led[0]}]
set_property -dict {PACKAGE_PIN J5  IOSTANDARD LVCMOS33} [get_ports {led[1]}]
set_property -dict {PACKAGE_PIN T9  IOSTANDARD LVCMOS33} [get_ports {led[2]}]
set_property -dict {PACKAGE_PIN T10 IOSTANDARD LVCMOS33} [get_ports {led[3]}]
set_property -dict {PACKAGE_PIN F6  IOSTANDARD LVCMOS33} [get_ports led0_g]   ;# RGB LD0 green
set_property -dict {PACKAGE_PIN G4  IOSTANDARD LVCMOS33} [get_ports led1_b]   ;# RGB LD1 blue
set_property -dict {PACKAGE_PIN A8  IOSTANDARD LVCMOS33} [get_ports sw0]      ;# SW0: effects bypass

## USB-UART (FT2232 channel B, /dev/ttyUSB1 on the Pi) for DiffVox coefficient frames, 921600 8N1
set_property -dict {PACKAGE_PIN A9  IOSTANDARD LVCMOS33} [get_ports uart_txd_in]
set_property -dict {PACKAGE_PIN D10 IOSTANDARD LVCMOS33} [get_ports uart_rxd_out]

## Pmod I2S2 on JA: top row = D/A (CS4344), bottom row = A/D (CS5343, jumper in SLV)
set_property -dict {PACKAGE_PIN G13 IOSTANDARD LVCMOS33} [get_ports tx_mclk]  ;# JA1
set_property -dict {PACKAGE_PIN B11 IOSTANDARD LVCMOS33} [get_ports tx_lrck]  ;# JA2
set_property -dict {PACKAGE_PIN A11 IOSTANDARD LVCMOS33} [get_ports tx_sclk]  ;# JA3
set_property -dict {PACKAGE_PIN D12 IOSTANDARD LVCMOS33} [get_ports tx_data]  ;# JA4
set_property -dict {PACKAGE_PIN D13 IOSTANDARD LVCMOS33} [get_ports rx_mclk]  ;# JA7
set_property -dict {PACKAGE_PIN B18 IOSTANDARD LVCMOS33} [get_ports rx_lrck]  ;# JA8
set_property -dict {PACKAGE_PIN A18 IOSTANDARD LVCMOS33} [get_ports rx_sclk]  ;# JA9
set_property -dict {PACKAGE_PIN K16 IOSTANDARD LVCMOS33} [get_ports rx_data]  ;# JA10

## I2S timing. Every I2S pin is driven/sampled by a single register in the MCLK domain inside the
## I2S cores. SCLK (2.8224 MHz) and LRCLK leave the FPGA together with the data they qualify, so the
## converters see them with matched board delay. Data changes on the SCLK falling edge and is
## sampled on the rising edge, giving ~175 ns of margin; only the FPGA register-to-pad delay
## matters. Bound those paths so the tools keep them short instead of leaving them unconstrained.
set i2s_out [get_ports {tx_lrck tx_sclk tx_data rx_lrck rx_sclk}]
set_max_delay -datapath_only 15.000 -from [all_fanin -startpoints_only -flat -only_cells $i2s_out] -to $i2s_out

## MCLK is forwarded to both converters through ODDRs.
create_generated_clock -name tx_mclk_fwd -source [get_pins u_tx_mclk_oddr/C] -divide_by 1 [get_ports tx_mclk]
create_generated_clock -name rx_mclk_fwd -source [get_pins u_rx_mclk_oddr/C] -divide_by 1 [get_ports rx_mclk]

## A/D SDOUT changes after the SCLK falling edge, which the receiver launches on an MCLK edge:
## SCLK pad delay + board + CS5343 SCLK-to-SDOUT stays below 50 ns. The receiver samples it
## at least two MCLK periods later; timing it against the next MCLK edge (88.6 ns) is conservative.
set_input_delay -clock rx_mclk_fwd -max 50.000 [get_ports rx_data]
set_input_delay -clock rx_mclk_fwd -min 0.000  [get_ports rx_data]

## Asynchronous / human-speed I/O
set_false_path -from [get_ports ck_rst]
set_false_path -to   [get_ports {led[*] led0_g led1_b}]
## sw0 and uart_txd_in are asynchronous to every clock; each goes straight into a 2-flop
## synchroniser (diffvox_axis bypass_sync, uart_rx rx_sync). The UART bit period is 1.08 us,
## so the pad delay to uart_rxd_out is irrelevant to the receiver.
set_false_path -from [get_ports {sw0 uart_txd_in}]
set_false_path -to   [get_ports uart_rxd_out]

## Configuration
set_property CFGBVS VCCO        [current_design]
set_property CONFIG_VOLTAGE 3.3 [current_design]
set_property BITSTREAM.GENERAL.COMPRESS TRUE [current_design]
## Boot from the Arty's 16 MB Quad-SPI flash (MODE jumper JP1 fitted): 4-bit bus at 33 MHz.
set_property CONFIG_MODE SPIx4 [current_design]
set_property BITSTREAM.CONFIG.SPI_BUSWIDTH 4 [current_design]
set_property BITSTREAM.CONFIG.CONFIGRATE 33 [current_design]
