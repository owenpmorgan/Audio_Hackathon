-- tb_diffvox_core.vhd - end-to-end test: Pi frame over UART -> coefficients -> PEQ audio.
--
--   1. sends sim/frame.hex with one payload byte flipped   -> expects NAK (0x15)
--   2. sends sim/frame.hex intact                          -> expects ACK (0x06)
--   3. plays sim/input.txt through, compares every output with sim/expected.txt
--      (written by model/peq_model.c: must match bit for bit)
-- Run from the sim/ directory (see sim/run_xsim.sh). UART runs at 16 clocks per bit here
-- to keep the simulation short; the real build uses 108 (921600 baud).

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
use std.textio.all;

entity tb_diffvox_core is
end entity;

architecture sim of tb_diffvox_core is
    constant CLK_PERIOD   : time     := 10 ns;
    constant CLKS_PER_BIT : positive := 16;
    constant BIT_TIME     : time     := CLK_PERIOD * CLKS_PER_BIT;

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
    signal done        : boolean := false;
    signal reply       : std_logic_vector(7 downto 0) := (others => '0');
    signal n_replies   : natural := 0;

    type byte_arr is array (natural range <>) of std_logic_vector(7 downto 0);
    constant MAX_FRAME : natural := 8192;

    procedure uart_send(signal line_o : out std_logic; b : std_logic_vector(7 downto 0)) is
    begin
        line_o <= '0'; wait for BIT_TIME;                       -- start
        for i in 0 to 7 loop
            line_o <= b(i); wait for BIT_TIME;                  -- data, LSB first
        end loop;
        line_o <= '1'; wait for BIT_TIME;                       -- stop
    end procedure;

begin
    clk <= not clk after CLK_PERIOD / 2 when not done;

    dut : entity work.diffvox_core
        generic map (CLKS_PER_BIT => CLKS_PER_BIT, TIMEOUT_CLKS => 100_000)
        port map (
            clk => clk, rst => rst, uart_rx_i => rx_line, uart_tx_o => tx_line,
            sample_tick => sample_tick, audio_in => audio_in, out_valid => out_valid,
            audio_out_l => out_l, audio_out_r => out_r, frames_ok => frames_ok);

    -- Listens to the FPGA's TX line all the time. (The reply can start before the testbench
    -- has finished sending the last stop bit, so it can't be received inline.)
    monitor : process
        variable b : std_logic_vector(7 downto 0);
    begin
        wait until tx_line = '0';                               -- start bit
        wait for BIT_TIME * 1.5;                                -- to the middle of bit 0
        for i in 0 to 7 loop
            b(i) := tx_line; wait for BIT_TIME;
        end loop;
        reply     <= b;
        n_replies <= n_replies + 1;
    end process;

    stim : process
        file     f_frame, f_in, f_exp : text;
        variable l        : line;
        variable b        : std_logic_vector(7 downto 0);
        variable frame    : byte_arr(0 to MAX_FRAME - 1);
        variable n_bytes  : natural := 0;
        variable x, y_exp : integer;
        variable n, errs  : natural := 0;
    begin
        -- load the frame the Pi would send
        file_open(f_frame, "frame.hex", read_mode);
        while not endfile(f_frame) loop
            readline(f_frame, l);
            hread(l, b);
            frame(n_bytes) := b;
            n_bytes := n_bytes + 1;
        end loop;
        file_close(f_frame);
        report "frame: " & integer'image(n_bytes) & " bytes";

        wait for 100 ns;
        rst <= '0';
        wait for 1 us;

        -- 1. corrupted frame -> NAK
        frame(100) := not frame(100);
        for i in 0 to n_bytes - 1 loop
            uart_send(rx_line, frame(i));
        end loop;
        frame(100) := not frame(100);
        if n_replies /= 1 then wait until n_replies = 1; end if;
        assert reply = x"15" report "expected NAK for corrupted frame, got " & to_hstring(reply) severity error;
        report "corrupted frame -> " & to_hstring(reply);
        wait for BIT_TIME * 2;

        -- 2. good frame -> ACK
        for i in 0 to n_bytes - 1 loop
            uart_send(rx_line, frame(i));
        end loop;
        if n_replies /= 2 then wait until n_replies = 2; end if;
        assert reply = x"06" report "expected ACK for good frame, got " & to_hstring(reply) severity error;
        report "good frame -> " & to_hstring(reply) & ", frames_ok = " & integer'image(to_integer(frames_ok));

        -- 3. audio: the first tick swaps the new coefficients in, then every sample is checked
        file_open(f_in, "input.txt", read_mode);
        file_open(f_exp, "expected.txt", read_mode);
        while not endfile(f_in) loop
            readline(f_in, l);  read(l, x);
            readline(f_exp, l); read(l, y_exp);

            wait until rising_edge(clk);
            audio_in    <= to_signed(x, 24);
            sample_tick <= '1';
            wait until rising_edge(clk);
            sample_tick <= '0';
            wait until rising_edge(clk) and out_valid = '1';

            if to_integer(out_l) /= y_exp or out_r /= out_l then
                if errs < 10 then
                    report "sample " & integer'image(n) & ": got " & integer'image(to_integer(out_l))
                         & ", expected " & integer'image(y_exp) severity error;
                end if;
                errs := errs + 1;
            end if;
            n := n + 1;
        end loop;
        file_close(f_in);
        file_close(f_exp);

        if errs = 0 then
            report "PASS: " & integer'image(n) & " samples bit-exact with the C model";
        else
            report "FAIL: " & integer'image(errs) & " of " & integer'image(n) & " samples differ" severity failure;
        end if;
        done <= true;
        wait;
    end process;
end architecture;
