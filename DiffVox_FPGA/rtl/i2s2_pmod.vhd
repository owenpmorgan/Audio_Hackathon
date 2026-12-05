-- i2s2_pmod.vhd - Digilent Pmod I2S2 (CS5343 ADC, CS4344 DAC) as I2S master, plus the
-- crossing into the 100 MHz effects clock.
--
-- The FPGA makes every audio clock for both chips (the DAC is always a slave; put the
-- Pmod's ADC jumper in SLAVE so the CS5343 follows our clocks too):
--   MCLK = 11.2896 MHz = 256 x fs   (from the MMCM in diffvox_top)
--   SCLK = MCLK / 4   = 2.8224 MHz = 64 x fs  (32 bits per channel)
--   LRCK = MCLK / 256 = 44.1 kHz              (low = left, I2S)
-- A free-running 8-bit counter c in the MCLK domain makes all of them:
--   c(1) = SCLK, c(7) = LRCK, c(6 downto 2) = bit slot 0..31 within the channel.
-- I2S puts the MSB one SCLK after LRCK changes: slot 1 = bit 23 ... slot 24 = bit 0.
-- All outputs are registered, so SCLK, LRCK and SDIN leave the FPGA together:
--   TX: SDIN changes on SCLK's falling edge; the DAC samples it on the rising edge.
--   RX: the ADC changes SDOUT on the falling edge; we sample on the rising edge.
--
-- CLOCK CROSSING. Audio runs on mclk, the effects on clk (100 MHz); the two are unrelated.
-- Each crossing is a held data word plus a toggle: the word is written, then the toggle
-- flips. The other side passes the toggle through 2 flip-flops and, on a change, copies
-- the word, which by then has been stable for many cycles and stays so for a whole
-- sample period (22.7 us). Constrain the two clocks as asynchronous (diffvox_top.xdc).
--   in:  once per frame the left ADC sample goes to the core with a one-clk sample_tick.
--        DiffVox is mono in, so only the left input is used.
--   out: each core result is queued and starts playing at the next frame.
-- Total latency in to out: 3 samples (68 us), measured in tb_diffvox_top.

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity i2s2_pmod is
    port (
        -- audio clock domain
        mclk        : in  std_logic;                      -- 11.2896 MHz
        mclk_rst    : in  std_logic;                      -- synchronous to mclk
        da_lrck     : out std_logic;
        da_sclk     : out std_logic;
        da_sdin     : out std_logic;
        ad_lrck     : out std_logic;
        ad_sclk     : out std_logic;
        ad_sdout    : in  std_logic;
        -- effects clock domain
        clk         : in  std_logic;                      -- 100 MHz
        rst         : in  std_logic;
        sample_tick : out std_logic;                      -- to diffvox_core
        audio_in    : out signed(23 downto 0);
        out_valid   : in  std_logic;                      -- from diffvox_core
        audio_out_l : in  signed(23 downto 0);
        audio_out_r : in  signed(23 downto 0)
    );
end entity;

architecture rtl of i2s2_pmod is
    -- ---------------------------------------------------------------- mclk domain
    signal c          : unsigned(7 downto 0) := (others => '0');
    signal sclk_r     : std_logic := '0';
    signal lrck_r     : std_logic := '0';
    signal sdin_r     : std_logic := '0';
    signal sdout_r    : std_logic := '0';
    signal rx_shift   : std_logic_vector(23 downto 0) := (others => '0');
    signal rx_left    : std_logic_vector(23 downto 0) := (others => '0');
    signal tx_l, tx_r : std_logic_vector(23 downto 0) := (others => '0');   -- playing now
    signal nx_l, nx_r : std_logic_vector(23 downto 0) := (others => '0');   -- queued for next frame

    -- crossing registers (written in one domain, read in the other)
    signal in_word    : std_logic_vector(23 downto 0) := (others => '0');
    signal in_tog     : std_logic := '0';
    signal out_word_l : std_logic_vector(23 downto 0) := (others => '0');
    signal out_word_r : std_logic_vector(23 downto 0) := (others => '0');
    signal out_tog    : std_logic := '0';

    signal out_tog_s  : std_logic_vector(2 downto 0) := (others => '0');    -- sync into mclk

    -- ---------------------------------------------------------------- clk domain
    signal in_tog_s   : std_logic_vector(2 downto 0) := (others => '0');    -- sync into clk

    attribute ASYNC_REG : string;
    attribute ASYNC_REG of out_tog_s : signal is "TRUE";
    attribute ASYNC_REG of in_tog_s  : signal is "TRUE";
begin
    -- ================================================================ mclk domain
    process (mclk)
        variable slot : natural range 0 to 31;
        variable bitn : natural range 0 to 23;
    begin
        if rising_edge(mclk) then
            if mclk_rst = '1' then
                c <= (others => '0');
                sclk_r <= '0'; lrck_r <= '0'; sdin_r <= '0';
            else
                c       <= c + 1;
                sclk_r  <= c(1);
                lrck_r  <= c(7);
                sdout_r <= ad_sdout;                          -- sampled at SCLK's rising edge
                slot    := to_integer(c(6 downto 2));

                -- TX: set the next bit at the start of each slot (SCLK about to fall)
                if c(1 downto 0) = "00" then
                    if slot >= 1 and slot <= 24 then
                        bitn := 24 - slot;
                        if c(7) = '0' then sdin_r <= tx_l(bitn); else sdin_r <= tx_r(bitn); end if;
                    else
                        sdin_r <= '0';
                    end if;
                end if;

                -- RX: sdout_r holds the bit sampled at this slot's rising SCLK edge
                if c(1 downto 0) = "11" then
                    if slot >= 1 and slot <= 24 then
                        rx_shift(24 - slot) <= sdout_r;
                    end if;
                    if slot = 31 and c(7) = '0' then
                        rx_left <= rx_shift;                  -- left channel complete
                    end if;
                end if;

                -- End of frame: send the left sample to the core, start playing the queue.
                if c = 255 then
                    in_word <= rx_left;
                    in_tog  <= not in_tog;
                    tx_l    <= nx_l;
                    tx_r    <= nx_r;
                end if;

                -- A result from the core: queue it for the next frame.
                out_tog_s <= out_tog_s(1 downto 0) & out_tog;
                if out_tog_s(2) /= out_tog_s(1) then
                    nx_l <= out_word_l;
                    nx_r <= out_word_r;
                end if;
            end if;
        end if;
    end process;

    da_sclk <= sclk_r;
    da_lrck <= lrck_r;
    da_sdin <= sdin_r;
    ad_sclk <= sclk_r;
    ad_lrck <= lrck_r;

    -- ================================================================ clk domain
    process (clk)
    begin
        if rising_edge(clk) then
            sample_tick <= '0';
            in_tog_s <= in_tog_s(1 downto 0) & in_tog;
            if rst = '0' and in_tog_s(2) /= in_tog_s(1) then
                audio_in    <= signed(in_word);
                sample_tick <= '1';
            end if;

            if out_valid = '1' then
                out_word_l <= std_logic_vector(audio_out_l);
                out_word_r <= std_logic_vector(audio_out_r);
                out_tog    <= not out_tog;
            end if;
        end if;
    end process;
end architecture;
