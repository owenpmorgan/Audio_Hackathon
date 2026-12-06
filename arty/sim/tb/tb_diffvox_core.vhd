-- tb_diffvox_core.vhd - end-to-end test of diffvox_core: Pi frame over UART -> coefficients ->
-- PEQ -> ping-pong delay.
--
--   1. sends the example frame with one payload byte flipped   -> expects NAK (0x15), frames_ok = 0
--   2. sends the frame intact                                  -> expects ACK (0x06), frames_ok = 1
--   3. plays the C model's test input (sweep, 40 Hz tone, noise; 0.4 s, so several 120 ms
--      echoes go round the delay lines) and requires every L and R output sample to equal
--      sw/diffvox/diffvox_model.c bit for bit
-- Vectors: sim/tb/diffvox_vectors_pkg.vhd (python3 sim/gen_diffvox_vectors.py).
-- UART runs at 16 clocks per bit here to keep the simulation short; the build uses 108.

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
use work.diffvox_vectors_pkg.all;

entity tb_diffvox_core is
end entity;

architecture sim of tb_diffvox_core is
    constant CLK_PERIOD   : time     := 10 ns;
    constant CLKS_PER_BIT : positive := 16;
    constant BIT_TIME     : time     := CLK_PERIOD * CLKS_PER_BIT;
    constant WATCHDOG_TIME: time     := 80 ms;

    signal clk         : std_logic := '0';
    signal rst         : std_logic := '1';
    signal rx_line     : std_logic := '1';
    signal tx_line     : std_logic;
    signal sample_tick : std_logic := '0';
    signal audio_in    : signed(23 downto 0) := (others => '0');
    signal out_valid   : std_logic;
    signal out_l       : signed(23 downto 0);
    signal out_r       : signed(23 downto 0);
    signal frames_ok   : unsigned(15 downto 0);
    signal reply       : std_logic_vector(7 downto 0) := (others => '0');
    signal n_replies   : natural := 0;

    procedure uart_send(signal line_o : out std_logic; b : std_logic_vector(7 downto 0)) is
    begin
        line_o <= '0'; wait for BIT_TIME;                       -- start
        for i in 0 to 7 loop
            line_o <= b(i); wait for BIT_TIME;                  -- data, LSB first
        end loop;
        line_o <= '1'; wait for BIT_TIME;                       -- stop
    end procedure;
begin
    clk <= not clk after CLK_PERIOD / 2;

    dut : entity work.diffvox_core
        generic map (CLKS_PER_BIT => CLKS_PER_BIT, TIMEOUT_CLKS => 100_000)
        port map (
            clk => clk, rst => rst, uart_rx_i => rx_line, uart_tx_o => tx_line,
            sample_tick => sample_tick, audio_in => audio_in, out_valid => out_valid,
            audio_out_l => out_l, audio_out_r => out_r, frames_ok => frames_ok);

    -- The reply can start before the last stop bit has been sent, so listen all the time.
    monitor : process
        variable b : std_logic_vector(7 downto 0);
    begin
        wait until tx_line = '0';
        wait for BIT_TIME * 1.5;
        for i in 0 to 7 loop
            b(i) := tx_line; wait for BIT_TIME;
        end loop;
        reply     <= b;
        n_replies <= n_replies + 1;
    end process;

    watchdog : process
    begin
        wait for WATCHDOG_TIME;
        report "TEST FAILED (watchdog timeout)";
        std.env.finish;
    end process;

    stim : process
        variable errs, checks : natural := 0;

        procedure check(cond : boolean; what : string) is
        begin
            checks := checks + 1;
            if not cond then
                errs := errs + 1;
                report "CHECK FAILED: " & what severity error;
            end if;
        end procedure;

        procedure send_frame(corrupt_at : integer) is
            variable b : std_logic_vector(7 downto 0);
        begin
            for i in FRAME_BYTES'range loop
                b := std_logic_vector(to_unsigned(FRAME_BYTES(i), 8));
                if i = corrupt_at then b := not b; end if;
                uart_send(rx_line, b);
            end loop;
        end procedure;

        variable y_errs : natural := 0;
    begin
        wait for 100 ns;
        rst <= '0';
        wait for 1 us;

        -- 1. corrupted frame
        send_frame(100);
        if n_replies /= 1 then wait until n_replies = 1; end if;
        check(reply = x"15", "corrupted frame answered with NAK, got " & to_hstring(reply));
        check(frames_ok = 0, "frames_ok stays 0 after a bad frame");
        wait for BIT_TIME * 2;

        -- 2. good frame
        send_frame(-1);
        if n_replies /= 2 then wait until n_replies = 2; end if;
        check(reply = x"06", "good frame answered with ACK, got " & to_hstring(reply));
        check(frames_ok = 1, "frames_ok = 1 after the good frame");

        -- 3. audio: the first tick swaps the new coefficients in, then every sample is checked
        for n in 0 to N_SAMPLES - 1 loop
            wait until rising_edge(clk);
            audio_in    <= to_signed(VEC_IN(n), 24);
            sample_tick <= '1';
            wait until rising_edge(clk);
            sample_tick <= '0';
            wait until rising_edge(clk) and out_valid = '1';
            if to_integer(out_l) /= VEC_EXP_L(n) or to_integer(out_r) /= VEC_EXP_R(n) then
                if y_errs < 10 then
                    report "sample " & integer'image(n) & ": got " & integer'image(to_integer(out_l))
                         & "/" & integer'image(to_integer(out_r))
                         & ", expected " & integer'image(VEC_EXP_L(n)) & "/" & integer'image(VEC_EXP_R(n));
                end if;
                y_errs := y_errs + 1;
            end if;
        end loop;
        check(y_errs = 0, integer'image(y_errs) & " of " & integer'image(N_SAMPLES)
                          & " samples differ from the C model");

        if errs = 0 then
            report "TEST PASSED (" & integer'image(checks) & " checks, " & integer'image(N_SAMPLES)
                   & " samples bit-exact with the C model)";
        else
            report "TEST FAILED (" & integer'image(errs) & "/" & integer'image(checks) & " checks failed)";
        end if;
        std.env.finish;
    end process;
end architecture;
