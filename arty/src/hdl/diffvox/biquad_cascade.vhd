-- biquad_cascade.vhd - N biquads in series, computed one multiply per clock.
--
-- Used for the PEQ (6 stages); the same block will serve the reverb post-EQ (the delay has
-- its own two-line engine, pingpong_delay). Bit-exact with sw/diffvox/diffvox_model.c:
--
--   per stage, Direct Form I with first-order error feedback:
--     acc = e + b0*x + b1*x1 + b2*x2 - a1*y1 - a2*y2      64-bit
--     y   = acc >> FRAC  (floor),  e = low FRAC bits of acc (the discarded fraction)
--     saturate y to 24 bits (and clear e if it saturated)
--
-- Samples are signed 24-bit, coefficients signed 32-bit Q4.28 read from a coef_ram
-- (5 words per stage: b0 b1 b2 a1 a2). One sample takes about 8 clocks per stage: 48
-- clocks for 6 stages, against 2267 available per sample at 44.1 kHz / 100 MHz. That
-- slack is why one multiplier, reused, is enough.
--
-- Timing within a stage (k = cycle counter in state MAC):
--   k = 0..4  rd_addr = stage*5 + k           (coef_ram registers rd_data a cycle later)
--             d_reg <= data(k)                data = x, x1, x2, y1, y2
--   k = 1..5  prod <= coef(k-1) * d_reg
--   k = 2..6  acc  <= acc +/- prod            (minus for the a1, a2 terms)

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity biquad_cascade is
    generic (
        N_STAGES : positive := 6;
        FRAC     : natural  := 28
    );
    port (
        clk       : in  std_logic;
        rst       : in  std_logic;
        in_valid  : in  std_logic;                         -- one clk, starts a sample
        x_in      : in  signed(23 downto 0);
        out_valid : out std_logic;                         -- one clk, y_out is ready
        y_out     : out signed(23 downto 0);
        rd_addr   : out natural range 0 to 5 * N_STAGES - 1;
        rd_data   : in  signed(31 downto 0)
    );
end entity;

architecture rtl of biquad_cascade is
    type state_t is (IDLE, MAC, FIN);
    type smp_arr is array (0 to N_STAGES - 1) of signed(23 downto 0);
    type err_arr is array (0 to N_STAGES - 1) of unsigned(FRAC - 1 downto 0);

    constant S24_MAX : signed(63 - FRAC downto 0) := to_signed(2 ** 23 - 1, 64 - FRAC);
    constant S24_MIN : signed(63 - FRAC downto 0) := to_signed(-(2 ** 23), 64 - FRAC);

    signal state    : state_t := IDLE;
    signal stage    : natural range 0 to N_STAGES - 1 := 0;
    signal k        : natural range 0 to 6 := 0;
    signal x_cur    : signed(23 downto 0) := (others => '0');
    signal x1, x2   : smp_arr := (others => (others => '0'));
    signal y1, y2   : smp_arr := (others => (others => '0'));
    signal e        : err_arr := (others => (others => '0'));
    signal acc      : signed(63 downto 0) := (others => '0');
    signal prod     : signed(55 downto 0) := (others => '0');
    signal prod_neg : std_logic := '0';
    signal d_reg    : signed(23 downto 0) := (others => '0');
    signal d_neg    : std_logic := '0';
begin
    rd_addr <= stage * 5 + k when (state = MAC and k <= 4) else stage * 5;

    process (clk)
        variable y_wid : signed(63 - FRAC downto 0);
        variable y     : signed(23 downto 0);
        variable e_new : unsigned(FRAC - 1 downto 0);
    begin
        if rising_edge(clk) then
            out_valid <= '0';

            if rst = '1' then
                state <= IDLE;
                x1 <= (others => (others => '0'));
                x2 <= (others => (others => '0'));
                y1 <= (others => (others => '0'));
                y2 <= (others => (others => '0'));
                e  <= (others => (others => '0'));
            else
                case state is
                    when IDLE =>
                        if in_valid = '1' then
                            x_cur <= x_in;
                            stage <= 0;
                            k     <= 0;
                            state <= MAC;
                        end if;

                    when MAC =>
                        -- start the accumulator at the error fed back from last sample
                        if k = 0 then
                            acc <= signed(resize(e(stage), 64));
                        end if;

                        -- pick the data word for term k now, a cycle ahead of its multiply
                        -- (the 30-way select and the multiplier in one cycle was the
                        -- critical path)
                        if k <= 4 then
                            case k is
                                when 0      => d_reg <= x_cur;
                                when 1      => d_reg <= x1(stage);
                                when 2      => d_reg <= x2(stage);
                                when 3      => d_reg <= y1(stage);
                                when others => d_reg <= y2(stage);
                            end case;
                            if k >= 3 then d_neg <= '1'; else d_neg <= '0'; end if;
                        end if;

                        -- multiply: coefficient k-1 has arrived from coef_ram
                        if k >= 1 and k <= 5 then
                            prod     <= rd_data * d_reg;
                            prod_neg <= d_neg;
                        end if;

                        -- accumulate the product from the previous cycle
                        if k >= 2 then
                            if prod_neg = '1' then
                                acc <= acc - resize(prod, 64);
                            else
                                acc <= acc + resize(prod, 64);
                            end if;
                        end if;

                        if k = 6 then
                            state <= FIN;
                        else
                            k <= k + 1;
                        end if;

                    when FIN =>
                        y_wid := acc(63 downto FRAC);                  -- floor(acc / 2^FRAC)
                        e_new := unsigned(acc(FRAC - 1 downto 0));     -- what floor threw away
                        if y_wid > S24_MAX then
                            y := S24_MAX(23 downto 0); e_new := (others => '0');
                        elsif y_wid < S24_MIN then
                            y := S24_MIN(23 downto 0); e_new := (others => '0');
                        else
                            y := y_wid(23 downto 0);
                        end if;

                        e(stage)  <= e_new;
                        x2(stage) <= x1(stage);
                        x1(stage) <= x_cur;
                        y2(stage) <= y1(stage);
                        y1(stage) <= y;
                        x_cur     <= y;                                -- into the next stage

                        if stage = N_STAGES - 1 then
                            y_out     <= y;
                            out_valid <= '1';
                            state     <= IDLE;
                        else
                            stage <= stage + 1;
                            k     <= 0;
                            state <= MAC;
                        end if;
                end case;
            end if;
        end if;
    end process;
end architecture;
