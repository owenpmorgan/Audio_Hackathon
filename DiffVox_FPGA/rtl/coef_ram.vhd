-- coef_ram.vhd - one effect's coefficients, double-buffered.
--
-- Holds two banks of NWORDS words. coef_loader broadcasts every payload word; this block
-- keeps the ones in [BASE, BASE + NWORDS) and writes them into the bank that is NOT active.
-- The engine reads the active bank with one clock of latency (registered output), which
-- lets Vivado map this to LUTRAM or BRAM.
--
-- INIT_BIQUADS = true starts both banks as passthrough biquads (b0 = 1.0, rest 0), so the
-- audio path is a clean wire until the first frame arrives.

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
use work.coef_map_pkg.all;

entity coef_ram is
    generic (
        BASE         : natural;
        NWORDS       : positive;
        INIT_BIQUADS : boolean := false
    );
    port (
        clk         : in  std_logic;
        wr_en       : in  std_logic;
        wr_addr     : in  natural range 0 to TOTAL_WORDS - 1;
        wr_data     : in  std_logic_vector(31 downto 0);
        active_bank : in  std_logic;
        rd_addr     : in  natural range 0 to NWORDS - 1;
        rd_data     : out signed(31 downto 0)
    );
end entity;

architecture rtl of coef_ram is
    type ram_t is array (0 to 2 * NWORDS - 1) of std_logic_vector(31 downto 0);

    function init_ram return ram_t is
        variable r : ram_t := (others => (others => '0'));
    begin
        if INIT_BIQUADS then
            for i in 0 to 2 * NWORDS - 1 loop
                if (i mod NWORDS) mod 5 = 0 then
                    r(i) := std_logic_vector(to_signed(2 ** COEF_FRAC, 32));   -- b0 = 1.0
                end if;
            end loop;
        end if;
        return r;
    end function;

    signal ram : ram_t := init_ram;
begin
    process (clk)
        variable wbank, rbank : natural range 0 to 1;
    begin
        if rising_edge(clk) then
            if active_bank = '1' then rbank := 1; wbank := 0; else rbank := 0; wbank := 1; end if;

            if wr_en = '1' and wr_addr >= BASE and wr_addr < BASE + NWORDS then
                ram(wbank * NWORDS + (wr_addr - BASE)) <= wr_data;
            end if;

            rd_data <= signed(ram(rbank * NWORDS + rd_addr));
        end if;
    end process;
end architecture;
