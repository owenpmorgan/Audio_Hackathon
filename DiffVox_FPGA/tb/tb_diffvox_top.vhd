-- tb_diffvox_top.vhd - the whole top level with models of the Pmod I2S2's two chips.
--
-- ADC model: an I2S slave sending a pseudo-random 24-bit sequence on the left channel and
-- its negation on the right (so we can tell which input the design uses).
-- DAC model: an I2S slave capturing what the FPGA sends.
-- No coefficient frame is sent, so the PEQ is in its power-up passthrough state and the
-- output must be exactly the LEFT input, on both channels, after a fixed delay.
-- This checks the I2S bit timing, the clock crossing and the latency.
--
-- It wires i2s2_pmod and diffvox_core exactly as diffvox_top does, but drives the
-- 11.2896 MHz audio clock from the testbench instead of the MMCM: Vivado's MMCM model
-- simulates its ~1 GHz internals and is far too slow for milliseconds of audio. The MMCM
-- settings are checked by the real build (synth/build.tcl).

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity tb_diffvox_top is
end entity;

architecture sim of tb_diffvox_top is
    constant N_FRAMES : natural := 60;

    constant MCLK_HALF : time := 44289 ps;                      -- 11.2896 MHz

    signal clk      : std_logic := '0';
    signal mclk     : std_logic := '0';
    signal rst      : std_logic := '1';
    signal da_lrck, da_sclk, da_sdin : std_logic;
    signal ad_lrck, ad_sclk          : std_logic;
    signal ad_sdout : std_logic := '0';
    signal uart_out : std_logic;
    signal sample_tick, out_valid    : std_logic;
    signal audio_in, out_l, out_r    : signed(23 downto 0);
    signal frames_ok : unsigned(15 downto 0);
    signal done     : boolean := false;

    type smp_arr is array (0 to 255) of integer;
    signal sent      : smp_arr := (others => 0);               -- left samples the ADC sent
    signal n_sent    : natural := 0;
    signal got_l     : smp_arr := (others => 0);               -- what the DAC received
    signal got_r     : smp_arr := (others => 0);
    signal n_got     : natural := 0;

    function prand(k : natural) return integer is              -- deterministic test values
        variable v : unsigned(31 downto 0);
    begin
        v := resize(to_unsigned(k, 32) * to_unsigned(1103515245, 32) + 12345, 32);
        return to_integer(signed(v(23 downto 0)));
    end function;
begin
    clk  <= not clk  after 5 ns      when not done;
    mclk <= not mclk after MCLK_HALF when not done;

    -- the same wiring as diffvox_top
    u_i2s : entity work.i2s2_pmod
        port map (
            mclk => mclk, mclk_rst => rst,
            da_lrck => da_lrck, da_sclk => da_sclk, da_sdin => da_sdin,
            ad_lrck => ad_lrck, ad_sclk => ad_sclk, ad_sdout => ad_sdout,
            clk => clk, rst => rst,
            sample_tick => sample_tick, audio_in => audio_in,
            out_valid => out_valid, audio_out_l => out_l, audio_out_r => out_r);

    u_core : entity work.diffvox_core
        port map (
            clk => clk, rst => rst, uart_rx_i => '1', uart_tx_o => uart_out,
            sample_tick => sample_tick, audio_in => audio_in, out_valid => out_valid,
            audio_out_l => out_l, audio_out_r => out_r, frames_ok => frames_ok);

    -- ADC: I2S slave. Counts SCLK rising edges since LRCK changed (edge 0 = slot 0) and
    -- drives the next slot's bit on each falling edge, so the MSB is there for edge 1.
    adc : process
        variable lr_prev : std_logic := '0';
        variable n_rise  : natural := 0;
        variable word    : signed(23 downto 0) := (others => '0');
        variable k       : natural := 0;
        variable slot    : natural;
    begin
        wait until rising_edge(ad_sclk);
        if ad_lrck /= lr_prev then
            n_rise := 0;
            if ad_lrck = '0' then                              -- new frame: left channel
                word := to_signed(prand(k), 24);
                sent(k mod 256) <= prand(k);
                k := k + 1;
                n_sent <= k;
            else
                word := to_signed(-prand(k - 1), 24);          -- right = negated left
            end if;
        else
            n_rise := n_rise + 1;
        end if;
        lr_prev := ad_lrck;

        wait until falling_edge(ad_sclk);
        slot := n_rise + 1;
        if slot >= 1 and slot <= 24 then
            ad_sdout <= word(24 - slot);
        else
            ad_sdout <= '0';
        end if;
    end process;

    -- DAC: I2S slave. Takes bit (slot) on rising edge `slot`, slots 1..24, MSB first.
    dac : process
        variable lr_prev : std_logic := '0';
        variable n_rise  : natural := 0;
        variable word    : std_logic_vector(23 downto 0);
        variable l_val   : integer := 0;
        variable n       : natural := 0;
    begin
        wait until rising_edge(da_sclk);
        if da_lrck /= lr_prev then n_rise := 0; else n_rise := n_rise + 1; end if;
        lr_prev := da_lrck;
        if n_rise >= 1 and n_rise <= 24 then
            word(24 - n_rise) := da_sdin;
        end if;
        if n_rise = 24 then
            if da_lrck = '0' then
                l_val := to_integer(signed(word));
            else
                got_l(n mod 256) <= l_val;
                got_r(n mod 256) <= to_integer(signed(word));
                n := n + 1;
                n_got <= n;
            end if;
        end if;
    end process;

    watchdog : process
    begin
        wait for 5 ms;
        if not done then
            report "TIMEOUT: frames sent=" & integer'image(n_sent)
                 & " received=" & integer'image(n_got) severity failure;
        end if;
        wait;
    end process;

    check : process
        variable lat, errs : integer;
    begin
        wait for 200 ns;
        rst <= '0';
        wait until n_got = N_FRAMES;
        wait for 1 us;


        -- find the latency: the first non-zero output must be some earlier input
        lat := -1;
        for j in 0 to N_FRAMES - 1 loop
            if got_l(j) /= 0 then
                for d in 0 to 8 loop
                    if j - d >= 0 and got_l(j) = sent(j - d) then lat := d; end if;
                end loop;
                exit;
            end if;
        end loop;
        assert lat >= 0 report "output never matched the input" severity failure;

        errs := 0;
        for j in 10 to N_FRAMES - 1 loop
            if got_l(j) /= sent(j - lat) or got_r(j) /= sent(j - lat) then
                if errs < 5 then
                    report "frame " & integer'image(j) & ": L " & integer'image(got_l(j)) & " R "
                         & integer'image(got_r(j)) & ", expected " & integer'image(sent(j - lat)) severity error;
                end if;
                errs := errs + 1;
            end if;
        end loop;

        if errs = 0 then
            report "PASS: " & integer'image(N_FRAMES - 10) & " frames, out L = out R = in L, latency "
                 & integer'image(lat) & " frames (" & integer'image(lat * 22676 / 1000) & " us)";
        else
            report "FAIL: " & integer'image(errs) & " frames wrong" severity failure;
        end if;
        done <= true;
        wait;
    end process;
end architecture;
