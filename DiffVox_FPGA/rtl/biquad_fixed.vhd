-- biquad_fixed.vhd - one biquad with its filter set by generics: no Pi, no UART, no RAM.
-- For dropping into another design (e.g. an I2S passthrough) to try the filter on its own.
--
-- The coefficients are worked out when Vivado elaborates the design (ieee.math_real, used only
-- for constants, so it synthesises fine), with the same RBJ formulas as host/diffvox_pack.py,
-- then rounded to Q4.28. The filter itself is biquad_cascade with one stage, so it behaves
-- exactly like a stage of the full PEQ.
--
--   FILTER   "HP" high-pass, "LP" low-pass   (use FREQ, Q)
--            "PK" peak, "LS" low shelf, "HS" high shelf   (use FREQ, Q, GAIN_DB)
--            "THRU" passthrough (b0 = 1), handy as a first check that the wiring is right
--   FS       sample rate in Hz
--
-- Interface: pulse in_valid for one clk with a new sample on x_in (signed 24-bit); about
-- 9 clks later out_valid pulses for one clk with y_out. Everything is on clk, so in_valid
-- must come from the same clock domain. For 16-bit audio, put it in the top bits:
-- x_in <= s16 & x"00", and take y_out(23 downto 8).
-- Two in series (e.g. two HPs at Q 0.54 and 1.31) give a steeper 4th-order slope.

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
use ieee.math_real.all;

entity biquad_fixed is
    generic (
        FILTER  : string := "HP";
        FREQ    : real   := 100.0;
        Q       : real   := 0.707;
        GAIN_DB : real   := 0.0;
        FS      : real   := 44100.0
    );
    port (
        clk       : in  std_logic;
        rst       : in  std_logic;
        in_valid  : in  std_logic;
        x_in      : in  signed(23 downto 0);
        out_valid : out std_logic;
        y_out     : out signed(23 downto 0)
    );
end entity;

architecture rtl of biquad_fixed is
    constant FRAC : natural := 28;

    type real5 is array (0 to 4) of real;                 -- b0 b1 b2 a1 a2, a0 = 1
    type coef_rom is array (0 to 4) of signed(31 downto 0);

    function design(f : string; fc, qq, g, fs : real) return real5 is
        constant w0    : real := MATH_2_PI * fc / fs;
        constant c     : real := cos(w0);
        constant alpha : real := sin(w0) / (2.0 * qq);
        constant A     : real := 10.0 ** (g / 40.0);
        constant sA    : real := sqrt(A);
        variable b0, b1, b2, a0, a1, a2 : real;
    begin
        if f = "HP" then
            b0 := (1.0 + c) / 2.0; b1 := -1.0 - c; b2 := b0;
            a0 := 1.0 + alpha;     a1 := -2.0 * c; a2 := 1.0 - alpha;
        elsif f = "LP" then
            b0 := (1.0 - c) / 2.0; b1 := 1.0 - c;  b2 := b0;
            a0 := 1.0 + alpha;     a1 := -2.0 * c; a2 := 1.0 - alpha;
        elsif f = "PK" then
            b0 := 1.0 + alpha * A; b1 := -2.0 * c; b2 := 1.0 - alpha * A;
            a0 := 1.0 + alpha / A; a1 := -2.0 * c; a2 := 1.0 - alpha / A;
        elsif f = "LS" then
            b0 := A * (A + 1.0 - (A - 1.0) * c + 2.0 * alpha * sA);
            b1 := 2.0 * A * (A - 1.0 - (A + 1.0) * c);
            b2 := A * (A + 1.0 - (A - 1.0) * c - 2.0 * alpha * sA);
            a0 := A + 1.0 + (A - 1.0) * c + 2.0 * alpha * sA;
            a1 := -2.0 * (A - 1.0 + (A + 1.0) * c);
            a2 := A + 1.0 + (A - 1.0) * c - 2.0 * alpha * sA;
        elsif f = "HS" then
            b0 := A * (A + 1.0 + (A - 1.0) * c + 2.0 * alpha * sA);
            b1 := -2.0 * A * (A - 1.0 + (A + 1.0) * c);
            b2 := A * (A + 1.0 + (A - 1.0) * c - 2.0 * alpha * sA);
            a0 := A + 1.0 - (A - 1.0) * c + 2.0 * alpha * sA;
            a1 := 2.0 * (A - 1.0 - (A + 1.0) * c);
            a2 := A + 1.0 - (A - 1.0) * c - 2.0 * alpha * sA;
        elsif f = "THRU" then
            b0 := 1.0; b1 := 0.0; b2 := 0.0; a0 := 1.0; a1 := 0.0; a2 := 0.0;
        else
            report "biquad_fixed: FILTER must be HP, LP, PK, LS, HS or THRU, not " & f
                severity failure;
        end if;
        return (b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0);
    end function;

    function to_q(x : real) return signed is
        variable v : real := round(x * 2.0 ** FRAC);
    begin
        if v > 2.0 ** 31 - 1.0 then v := 2.0 ** 31 - 1.0; end if;   -- saturate to Q4.28
        if v < -(2.0 ** 31)    then v := -(2.0 ** 31);    end if;
        if v >= 0.0 then
            return to_signed(integer(v), 32);
        else                                                       -- -2^31 isn't an integer
            return -to_signed(integer(-v - 1.0), 32) - 1;
        end if;
    end function;

    function make_rom return coef_rom is
        constant r : real5 := design(FILTER, FREQ, Q, GAIN_DB, FS);
        variable rom : coef_rom;
    begin
        for i in 0 to 4 loop
            rom(i) := to_q(r(i));
        end loop;
        return rom;
    end function;

    constant COEFS : coef_rom := make_rom;

    signal rd_addr : natural range 0 to 4;
    signal rd_data : signed(31 downto 0) := (others => '0');
begin
    -- one-cycle registered read, as biquad_cascade expects (same as coef_ram)
    process (clk)
    begin
        if rising_edge(clk) then
            rd_data <= COEFS(rd_addr);
        end if;
    end process;

    u_bq : entity work.biquad_cascade
        generic map (N_STAGES => 1, FRAC => FRAC)
        port map (
            clk => clk, rst => rst, in_valid => in_valid, x_in => x_in,
            out_valid => out_valid, y_out => y_out, rd_addr => rd_addr, rd_data => rd_data);
end architecture;
