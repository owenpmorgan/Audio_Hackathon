-- tb_biquad_fixed.vhd - checks biquad_fixed: THRU passes samples unchanged; HP 200 Hz has the
-- packer's coefficients (first output of a step), blocks DC, and passes 1 kHz at ~unity gain.
-- Run: cd sim && ./run_biquad_fixed.sh
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
use ieee.math_real.all;

entity tb_biquad_fixed is end entity;

architecture sim of tb_biquad_fixed is
    -- from host/diffvox_pack.py: to_q(highpass(44100, 200, 0.707))[0] // 64, i.e. b0 * 2^22
    constant HP_STEP0 : integer := 4110625;
    constant AMP      : integer := 2 ** 22;                -- half scale

    signal clk  : std_logic := '0';
    signal rst  : std_logic := '1';
    signal done : boolean := false;
    signal iv   : std_logic := '0';
    signal x    : signed(23 downto 0) := (others => '0');
    signal ov_t, ov_h : std_logic;
    signal y_t,  y_h  : signed(23 downto 0);
begin
    clk <= not clk after 5 ns when not done;

    u_thru : entity work.biquad_fixed generic map (FILTER => "THRU")
        port map (clk, rst, iv, x, ov_t, y_t);
    u_hp : entity work.biquad_fixed generic map (FILTER => "HP", FREQ => 200.0, Q => 0.707)
        port map (clk, rst, iv, x, ov_h, y_h);

    process
        variable errors : natural := 0;
        variable peak   : integer;

        procedure push(v : integer) is
        begin
            x <= to_signed(v, 24); iv <= '1';
            wait until rising_edge(clk); iv <= '0';
            wait until rising_edge(clk) and ov_h = '1';    -- both finish on the same clk
            for i in 1 to 10 loop wait until rising_edge(clk); end loop;
        end procedure;
    begin
        for i in 1 to 5 loop wait until rising_edge(clk); end loop;
        rst <= '0';
        wait until rising_edge(clk);

        -- 1. step: THRU must equal input; HP's first output is b0 * step; then it decays to ~0
        for n in 0 to 2999 loop
            push(AMP);
            if y_t /= to_signed(AMP, 24) then errors := errors + 1; end if;
            if n = 0 and to_integer(y_h) /= HP_STEP0 then
                report "HP first output " & integer'image(to_integer(y_h)) &
                       ", expected " & integer'image(HP_STEP0) severity error;
                errors := errors + 1;
            end if;
        end loop;
        report "HP after 3000 samples of DC: " & integer'image(to_integer(y_h));
        if abs(to_integer(y_h)) > 16 then
            report "HP did not block DC" severity error; errors := errors + 1;
        end if;

        -- 2. 1 kHz sine: THRU exact; HP gain should be 0.9992 (200 Hz 2nd-order HP at 1 kHz)
        peak := 0;
        for n in 0 to 4409 loop
            push(integer(real(AMP) * sin(MATH_2_PI * 1000.0 * real(n) / 44100.0)));
            if y_t /= x then errors := errors + 1; end if;
            if n >= 3969 and abs(to_integer(y_h)) > peak then peak := abs(to_integer(y_h)); end if;
        end loop;
        report "HP gain at 1 kHz: " & real'image(real(peak) / real(AMP)) & " (expect ~0.999)";
        if abs(real(peak) / real(AMP) - 0.9992) > 0.01 then
            report "HP gain at 1 kHz wrong" severity error; errors := errors + 1;
        end if;

        if errors = 0 then report "PASS: biquad_fixed THRU and HP 200 Hz";
        else report "FAIL: " & integer'image(errors) & " errors" severity error; end if;
        done <= true;
        wait;
    end process;
end architecture;
