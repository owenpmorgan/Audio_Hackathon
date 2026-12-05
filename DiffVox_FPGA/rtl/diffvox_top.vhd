-- diffvox_top.vhd - Arty A7-35T top level: Pmod I2S2 on JA, coefficients from the Pi over
-- the board's USB-UART, effects in diffvox_core. Pins: diffvox_top_arty.xdc.
--
--   JA top row    1 DA MCLK  2 DA LRCK  3 DA SCLK  4 DA SDIN    (line out)
--   JA bottom row 7 AD MCLK  8 AD LRCK  9 AD SCLK 10 AD SDOUT   (line in, jumper = SLAVE)
--   UART          the micro-USB port, plugged into the Pi, 921600 8N1 (/dev/ttyUSB1 on the Pi)
--   LED[2:0]      LD4-LD6: count of good coefficient frames received (wraps at 8)
--   LED[3]        LD7: MMCM locked (audio clock running)
--   CPU_RESETN    the red RESET button (ck_rst), active low

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
library unisim;
use unisim.vcomponents.all;

entity diffvox_top is
    generic (N_LEDS : positive := 4);                     -- LD4-LD7 on the Arty
    port (
        CLK100MHZ    : in  std_logic;
        CPU_RESETN   : in  std_logic;
        UART_TXD_IN  : in  std_logic;                     -- from the PC/Pi (FT2232 TX)
        UART_RXD_OUT : out std_logic;                     -- to the PC/Pi (ACK/NAK)
        -- Pmod I2S2 on JA (pin numbers are the Pmod's; see diffvox_top.xdc)
        DA_MCLK      : out std_logic;                     -- JA1
        DA_LRCK      : out std_logic;                     -- JA2
        DA_SCLK      : out std_logic;                     -- JA3
        DA_SDIN      : out std_logic;                     -- JA4
        AD_MCLK      : out std_logic;                     -- JA7
        AD_LRCK      : out std_logic;                     -- JA8
        AD_SCLK      : out std_logic;                     -- JA9
        AD_SDOUT     : in  std_logic;                     -- JA10
        LED          : out std_logic_vector(N_LEDS - 1 downto 0)
    );
end entity;

architecture rtl of diffvox_top is
    signal clk, mclk, mclk_unbuf, fb : std_logic;
    signal locked                    : std_logic;
    signal rst_sync                  : std_logic_vector(2 downto 0) := (others => '1');
    signal mrst_sync                 : std_logic_vector(2 downto 0) := (others => '1');
    signal rst, mrst                 : std_logic;

    signal sample_tick, out_valid    : std_logic;
    signal audio_in, out_l, out_r    : signed(23 downto 0);
    signal frames_ok                 : unsigned(15 downto 0);

    attribute ASYNC_REG : string;
    attribute ASYNC_REG of rst_sync  : signal is "TRUE";
    attribute ASYNC_REG of mrst_sync : signal is "TRUE";
begin
    clk <= CLK100MHZ;                                     -- the effects run on the board clock

    -- ---------------------------------------------------------------- audio clock
    -- 100 MHz / 3 x 31.625 = 1054.17 MHz VCO, / 93.375 = 11.28960 MHz (0.3 ppm) = 256 x 44.1 kHz
    u_mmcm : MMCME2_BASE
        generic map (
            CLKIN1_PERIOD    => 10.0,
            DIVCLK_DIVIDE    => 3,
            CLKFBOUT_MULT_F  => 31.625,
            CLKOUT0_DIVIDE_F => 93.375)
        port map (
            CLKIN1 => CLK100MHZ, CLKFBIN => fb, CLKFBOUT => fb, CLKOUT0 => mclk_unbuf,
            LOCKED => locked, RST => '0', PWRDWN => '0',
            CLKFBOUTB => open, CLKOUT0B => open, CLKOUT1 => open, CLKOUT1B => open,
            CLKOUT2 => open, CLKOUT2B => open, CLKOUT3 => open, CLKOUT3B => open,
            CLKOUT4 => open, CLKOUT5 => open, CLKOUT6 => open);

    u_bufg : BUFG port map (I => mclk_unbuf, O => mclk);

    -- Forward MCLK to the pins through ODDRs (the clean way to put a clock on a pin).
    -- An ODDR sits in the pin's own output logic, so each pin needs its own.
    u_oddr_da : ODDR
        generic map (DDR_CLK_EDGE => "SAME_EDGE")
        port map (Q => DA_MCLK, C => mclk, CE => '1', D1 => '1', D2 => '0', R => '0', S => '0');
    u_oddr_ad : ODDR
        generic map (DDR_CLK_EDGE => "SAME_EDGE")
        port map (Q => AD_MCLK, C => mclk, CE => '1', D1 => '1', D2 => '0', R => '0', S => '0');

    -- ---------------------------------------------------------------- resets
    -- Button (active low, asynchronous) synchronised into each clock domain. The audio
    -- side also stays in reset until the MMCM has locked.
    process (clk)
    begin
        if rising_edge(clk) then rst_sync <= rst_sync(1 downto 0) & (not CPU_RESETN); end if;
    end process;
    rst <= rst_sync(2);

    process (mclk)
    begin
        if rising_edge(mclk) then mrst_sync <= mrst_sync(1 downto 0) & ((not CPU_RESETN) or (not locked)); end if;
    end process;
    mrst <= mrst_sync(2);

    -- ---------------------------------------------------------------- audio in/out
    u_i2s : entity work.i2s2_pmod
        port map (
            mclk => mclk, mclk_rst => mrst,
            da_lrck => DA_LRCK, da_sclk => DA_SCLK, da_sdin => DA_SDIN,
            ad_lrck => AD_LRCK, ad_sclk => AD_SCLK, ad_sdout => AD_SDOUT,
            clk => clk, rst => rst,
            sample_tick => sample_tick, audio_in => audio_in,
            out_valid => out_valid, audio_out_l => out_l, audio_out_r => out_r);


    -- ---------------------------------------------------------------- effects
    u_core : entity work.diffvox_core
        port map (
            clk => clk, rst => rst, uart_rx_i => UART_TXD_IN, uart_tx_o => UART_RXD_OUT,
            sample_tick => sample_tick, audio_in => audio_in, out_valid => out_valid,
            audio_out_l => out_l, audio_out_r => out_r, frames_ok => frames_ok);

    -- top LED = audio clock locked, the rest count good frames (up to 8 of them)
    process (frames_ok, locked)
        variable l : std_logic_vector(N_LEDS - 1 downto 0);
    begin
        l := (others => '0');
        for i in 0 to N_LEDS - 2 loop
            if i < 8 then l(i) := frames_ok(i); end if;
        end loop;
        l(N_LEDS - 1) := locked;
        LED <= l;
    end process;
end architecture;
