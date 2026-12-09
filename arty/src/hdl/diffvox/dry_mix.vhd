-- dry_mix.vhd - DiffVox's SendFXsAndSum output sum: the panned dry signal plus the effects.
--
-- DiffVox (presets/rt_config.yaml: SendFXsAndSum(delay, FDN, cross_send, pan_direct)) outputs
--   Panning(x) + delay(x) + FDN(x + send * delay(x))
-- with x the signal before the sends (here the PEQ output). Until the FDN exists this adds the
-- dry signal, panned, to the delay output. Bit-exact with sw/diffvox/diffvox_model.c:
--
--   L = sat24(((gDL * x) >> FRAC) + wet_l),  R = sat24(((gDR * x) >> FRAC) + wet_r)   (floor)
--
-- Coefficients (coef_ram, MIX section, one clock read latency, Q4.28): 0 send (delay to FDN,
-- not used until the FDN exists), 1 gDL, 2 gDR = sqrt(2) [cos, sin](pan01 * pi/2), 1.0 each at
-- the centre. One multiplier, used twice; 5 clocks from in_valid to out_valid.

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity dry_mix is
    generic (
        NWORDS : positive := 8;
        FRAC   : natural  := 28
    );
    port (
        clk       : in  std_logic;
        rst       : in  std_logic;
        in_valid  : in  std_logic;                         -- one clk: dry_in, wet_l/r are ready
        dry_in    : in  signed(23 downto 0);
        wet_l     : in  signed(23 downto 0);
        wet_r     : in  signed(23 downto 0);
        out_valid : out std_logic;                         -- one clk, out_l/out_r are ready
        out_l     : out signed(23 downto 0);
        out_r     : out signed(23 downto 0);
        rd_addr   : out natural range 0 to NWORDS - 1;
        rd_data   : in  signed(31 downto 0)
    );
end entity;

architecture rtl of dry_mix is
    type state_t is (IDLE, RD_L, MUL_L, MUL_R, SUM_R);

    signal state      : state_t := IDLE;
    signal dry        : signed(23 downto 0) := (others => '0');
    signal wl, wr     : signed(23 downto 0) := (others => '0');
    signal prod       : signed(55 downto 0) := (others => '0');

    function mix_sat(p : signed(55 downto 0); w : signed(23 downto 0)) return signed is
        constant HI : signed(56 - FRAC downto 0) := to_signed(2 ** 23 - 1, 57 - FRAC);
        constant LO : signed(56 - FRAC downto 0) := to_signed(-(2 ** 23), 57 - FRAC);
        variable s  : signed(56 - FRAC downto 0);
    begin
        s := resize(p(55 downto FRAC), 57 - FRAC) + resize(w, 57 - FRAC);   -- floor, then add
        if s > HI then
            return HI(23 downto 0);
        elsif s < LO then
            return LO(23 downto 0);
        else
            return s(23 downto 0);
        end if;
    end function;
begin
    rd_addr <= 1 when state = RD_L else 2 when state = MUL_L else 0;

    process (clk)
    begin
        if rising_edge(clk) then
            out_valid <= '0';
            if rst = '1' then
                state <= IDLE;
            else
                case state is
                    when IDLE =>
                        if in_valid = '1' then
                            dry   <= dry_in;
                            wl    <= wet_l;
                            wr    <= wet_r;
                            state <= RD_L;
                        end if;
                    when RD_L =>                                  -- rd_addr = 1 (gDL)
                        state <= MUL_L;
                    when MUL_L =>                                 -- gDL arrives; rd_addr = 2 (gDR)
                        prod  <= rd_data * dry;
                        state <= MUL_R;
                    when MUL_R =>                                 -- gDR arrives
                        out_l <= mix_sat(prod, wl);
                        prod  <= rd_data * dry;
                        state <= SUM_R;
                    when SUM_R =>
                        out_r     <= mix_sat(prod, wr);
                        out_valid <= '1';
                        state     <= IDLE;
                end case;
            end if;
        end if;
    end process;
end architecture;
