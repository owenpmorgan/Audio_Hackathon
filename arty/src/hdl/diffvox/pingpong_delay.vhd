-- pingpong_delay.vhd - DiffVox's ping-pong delay (modules/rt.py RealTimeDelay / rt_delay).
--
-- Mono in, stereo out. Two delay lines of D samples (L, R) in inferred block RAM, a low-pass
-- biquad on each line's feedback (feedback gain folded into its b coefficients), cross-fed so
-- the echoes alternate between the lines, and odd/even panning gains on the output. Bit-exact
-- with sw/diffvox/diffvox_model.c:
--
--   D  = clamp(word 0, 1, D_MAX); if p >= D: p = 0     (a new D keeps the line contents)
--   yL = L[p], yR = R[p]
--   sL = biquad_L(yL), sR = biquad_R(yR)                 DF-I + error feedback, as biquad_cascade
--   L[p] = sat24(x + sR), R[p] = sat24(sL)
--   outL = sat24((gLO*yL + gLE*yR) >> FRAC), outR = sat24((gRO*yL + gRE*yR) >> FRAC)   (floor)
--   p  = p + 1 < D ? p + 1 : 0
--
-- Coefficients (coef_ram, DELAY section, one clock read latency): 0 D, 1-5 b0 b1 b2 a1 a2,
-- 6-9 gLO gLE gRO gRE, Q4.28. One shared multiplier computes four sums of products in turn
-- (groups: 0 = biquad L, 1 = biquad R, 2 = out L, 3 = out R), with the same pipeline as
-- biquad_cascade: for term k, rd_addr/d_reg at k, prod at k+1, acc at k+2. About 35 clocks
-- per sample.
--
-- Reset clears the pointer and filter state but not the lines (block RAM can't be reset);
-- they start at 0 after configuration.

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity pingpong_delay is
    generic (
        D_MAX : positive := 22050;                         -- line length, samples
        FRAC  : natural  := 28
    );
    port (
        clk       : in  std_logic;
        rst       : in  std_logic;
        in_valid  : in  std_logic;                         -- one clk, starts a sample
        x_in      : in  signed(23 downto 0);
        out_valid : out std_logic;                         -- one clk, out_l/out_r are ready
        out_l     : out signed(23 downto 0);
        out_r     : out signed(23 downto 0);
        rd_addr   : out natural range 0 to 15;
        rd_data   : in  signed(31 downto 0)
    );
end entity;

architecture rtl of pingpong_delay is
    type state_t is (IDLE, GET_D, SET_P, RD_LINE, MAC, FIN, WR_LINE, ADVANCE);

    constant S24_MAX : signed(63 - FRAC downto 0) := to_signed(2 ** 23 - 1, 64 - FRAC);
    constant S24_MIN : signed(63 - FRAC downto 0) := to_signed(-(2 ** 23), 64 - FRAC);

    -- The delay lines: L and R side by side in 48-bit words, single port, read-before-write.
    -- A 22050-deep RAM would be padded to 32K and take 24 RAMB36 per line, so the depth is
    -- split into power-of-two segments (16K + 4K + 2K for 22050: about 33 RAMB36 for both
    -- lines). Latency 2: the segment's RAM register, then the segment mux register.
    function pow2_floor(n : natural) return natural is
        variable v : natural := 1;
    begin
        if n = 0 then return 0; end if;
        while v * 2 <= n loop v := v * 2; end loop;
        return v;
    end function;

    function pow2_ceil(n : natural) return natural is
        variable v : natural := 1;
    begin
        while v < n loop v := v * 2; end loop;
        return v;
    end function;

    type nat3 is array (0 to 2) of natural;
    constant SEG0     : natural := pow2_floor(D_MAX);
    constant SEG1     : natural := pow2_floor(D_MAX - SEG0);
    constant SEG_BASE : nat3 := (0, SEG0, SEG0 + SEG1);
    constant SEG_SIZE : nat3 := (SEG0, pow2_ceil(SEG1), pow2_ceil(D_MAX - SEG0 - SEG1));

    type word_arr is array (0 to 2) of std_logic_vector(47 downto 0);
    signal p          : natural range 0 to D_MAX - 1 := 0;
    signal sel, sel_q : natural range 0 to 2 := 0;
    signal line_we    : std_logic := '0';
    signal wd_l, wd_r : signed(23 downto 0) := (others => '0');
    signal q1         : word_arr := (others => (others => '0'));
    signal q2_l, q2_r : signed(23 downto 0) := (others => '0');

    signal state    : state_t := IDLE;
    signal grp      : natural range 0 to 3 := 0;
    signal k        : natural range 0 to 6 := 0;
    signal wait_cnt : natural range 0 to 2 := 0;
    signal d_len    : natural range 1 to D_MAX := 1;
    signal x_cur    : signed(23 downto 0) := (others => '0');
    signal y_l, y_r : signed(23 downto 0) := (others => '0');   -- line outputs this sample
    signal s_l, s_r : signed(23 downto 0) := (others => '0');   -- filtered feedback

    -- feedback filter state per line: x1 x2 y1 y2 e
    signal fx1_l, fx2_l, fy1_l, fy2_l : signed(23 downto 0) := (others => '0');
    signal fx1_r, fx2_r, fy1_r, fy2_r : signed(23 downto 0) := (others => '0');
    signal fe_l, fe_r                 : unsigned(FRAC - 1 downto 0) := (others => '0');

    signal acc      : signed(63 downto 0) := (others => '0');
    signal prod     : signed(55 downto 0) := (others => '0');
    signal prod_neg : std_logic := '0';
    signal d_reg    : signed(23 downto 0) := (others => '0');
    signal d_neg    : std_logic := '0';

    function n_terms(g : natural) return natural is
    begin
        if g <= 1 then return 5; else return 2; end if;
    end function;

    function coef_base(g : natural) return natural is
    begin
        case g is
            when 0 | 1  => return 1;
            when 2      => return 6;
            when others => return 8;
        end case;
    end function;

    function sat24(v : signed) return signed is
    begin
        if v > to_signed(2 ** 23 - 1, v'length) then
            return to_signed(2 ** 23 - 1, 24);
        elsif v < to_signed(-(2 ** 23), v'length) then
            return to_signed(-(2 ** 23), 24);
        else
            return resize(v, 24);
        end if;
    end function;
begin
    rd_addr <= coef_base(grp) + k when (state = MAC and k < n_terms(grp)) else 0;

    sel <= 0 when p < SEG_BASE(1) else 1 when p < SEG_BASE(2) else 2;

    gen_seg : for s in 0 to 2 generate
        type seg_t is array (0 to SEG_SIZE(s) - 1) of std_logic_vector(47 downto 0);
        signal ram : seg_t := (others => (others => '0'));
        attribute ram_style : string;
        attribute ram_style of ram : signal is "block";
    begin
        process (clk)
        begin
            if rising_edge(clk) then
                if line_we = '1' and sel = s then
                    ram(p mod SEG_SIZE(s)) <= std_logic_vector(wd_l & wd_r);
                end if;
                q1(s) <= ram(p mod SEG_SIZE(s));
            end if;
        end process;
    end generate;

    line_out : process (clk)
    begin
        if rising_edge(clk) then
            sel_q <= sel;
            q2_l  <= signed(q1(sel_q)(47 downto 24));
            q2_r  <= signed(q1(sel_q)(23 downto 0));
        end if;
    end process;

    engine : process (clk)
        variable dw    : signed(31 downto 0);
        variable y_wid : signed(63 - FRAC downto 0);
        variable y     : signed(23 downto 0);
        variable e_new : unsigned(FRAC - 1 downto 0);
    begin
        if rising_edge(clk) then
            out_valid <= '0';
            line_we   <= '0';

            if rst = '1' then
                state <= IDLE;
                p     <= 0;
                fx1_l <= (others => '0'); fx2_l <= (others => '0');
                fy1_l <= (others => '0'); fy2_l <= (others => '0');
                fx1_r <= (others => '0'); fx2_r <= (others => '0');
                fy1_r <= (others => '0'); fy2_r <= (others => '0');
                fe_l  <= (others => '0'); fe_r  <= (others => '0');
            else
                case state is
                    when IDLE =>
                        if in_valid = '1' then
                            x_cur <= x_in;
                            state <= GET_D;
                        end if;

                    when GET_D =>                                 -- rd_addr = 0 (D) now
                        state <= SET_P;

                    when SET_P =>                                 -- D has arrived
                        dw := rd_data;
                        if dw < 1 then
                            d_len <= 1;
                            p     <= 0;                           -- p >= 1 = D
                        elsif dw > D_MAX then
                            d_len <= D_MAX;
                        else
                            d_len <= to_integer(dw);
                            if p >= to_integer(dw) then
                                p <= 0;
                            end if;
                        end if;
                        wait_cnt <= 0;
                        state    <= RD_LINE;

                    when RD_LINE =>                               -- 2 RAM registers after p settles
                        if wait_cnt = 2 then
                            y_l   <= q2_l;
                            y_r   <= q2_r;
                            grp   <= 0;
                            k     <= 0;
                            state <= MAC;
                        else
                            wait_cnt <= wait_cnt + 1;
                        end if;

                    when MAC =>
                        if k = 0 then
                            case grp is
                                when 0      => acc <= signed(resize(fe_l, 64));
                                when 1      => acc <= signed(resize(fe_r, 64));
                                when others => acc <= (others => '0');
                            end case;
                        end if;

                        if k < n_terms(grp) then
                            case grp is
                                when 0 =>
                                    case k is
                                        when 0      => d_reg <= y_l;
                                        when 1      => d_reg <= fx1_l;
                                        when 2      => d_reg <= fx2_l;
                                        when 3      => d_reg <= fy1_l;
                                        when others => d_reg <= fy2_l;
                                    end case;
                                when 1 =>
                                    case k is
                                        when 0      => d_reg <= y_r;
                                        when 1      => d_reg <= fx1_r;
                                        when 2      => d_reg <= fx2_r;
                                        when 3      => d_reg <= fy1_r;
                                        when others => d_reg <= fy2_r;
                                    end case;
                                when others =>
                                    if k = 0 then d_reg <= y_l; else d_reg <= y_r; end if;
                            end case;
                            if grp <= 1 and k >= 3 then d_neg <= '1'; else d_neg <= '0'; end if;
                        end if;

                        if k >= 1 and k <= n_terms(grp) then
                            prod     <= rd_data * d_reg;
                            prod_neg <= d_neg;
                        end if;

                        if k >= 2 then
                            if prod_neg = '1' then
                                acc <= acc - resize(prod, 64);
                            else
                                acc <= acc + resize(prod, 64);
                            end if;
                        end if;

                        if k = n_terms(grp) + 1 then
                            state <= FIN;
                        else
                            k <= k + 1;
                        end if;

                    when FIN =>
                        y_wid := acc(63 downto FRAC);                  -- floor(acc / 2^FRAC)
                        e_new := unsigned(acc(FRAC - 1 downto 0));
                        if y_wid > S24_MAX then
                            y := S24_MAX(23 downto 0); e_new := (others => '0');
                        elsif y_wid < S24_MIN then
                            y := S24_MIN(23 downto 0); e_new := (others => '0');
                        else
                            y := y_wid(23 downto 0);
                        end if;

                        case grp is
                            when 0 =>
                                s_l <= y; fe_l <= e_new;
                                fx2_l <= fx1_l; fx1_l <= y_l; fy2_l <= fy1_l; fy1_l <= y;
                            when 1 =>
                                s_r <= y; fe_r <= e_new;
                                fx2_r <= fx1_r; fx1_r <= y_r; fy2_r <= fy1_r; fy1_r <= y;
                            when 2 =>
                                out_l <= y;
                            when others =>
                                out_r <= y;
                        end case;

                        if grp = 3 then
                            state <= WR_LINE;
                        else
                            grp   <= grp + 1;
                            k     <= 0;
                            state <= MAC;
                        end if;

                    when WR_LINE =>                               -- cross-feed: ping-pong
                        wd_l    <= sat24(resize(x_cur, 25) + resize(s_r, 25));
                        wd_r    <= s_l;
                        line_we <= '1';
                        state   <= ADVANCE;

                    when ADVANCE =>                               -- the line write happens now
                        if p + 1 < d_len then
                            p <= p + 1;
                        else
                            p <= 0;
                        end if;
                        out_valid <= '1';
                        state     <= IDLE;
                end case;
            end if;
        end if;
    end process;
end architecture;
