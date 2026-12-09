-- tb_dry_mix.vhd - unit test of dry_mix against sw/diffvox/diffvox_model.c.
--
-- Plays the segments of sim/tb/mix_vectors_pkg.vhd: centre, partial and hard pans, a negative
-- gain and gains below 1 (floor of negative products), gains > 1 that saturate both channels
-- both ways, zero dry gain (wet only), each with full-scale dry/wet edge cases. New MIX words are
-- applied between samples, as coef_ram's bank swap does. Every L/R output must equal the C
-- model bit for bit, out_valid must pulse exactly once per sample, within MAX_CLKS.
-- Vectors: python3 sim/gen_diffvox_vectors.py.

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
use work.mix_vectors_pkg.all;

entity tb_dry_mix is
end entity;

architecture sim of tb_dry_mix is
    constant CLK_PERIOD : time    := 10 ns;
    constant MAX_CLKS   : natural := 8;

    type coef_arr is array (0 to SEG_WORDS - 1) of integer;

    signal clk       : std_logic := '0';
    signal rst       : std_logic := '1';
    signal in_valid  : std_logic := '0';
    signal dry_in    : signed(23 downto 0) := (others => '0');
    signal wet_l     : signed(23 downto 0) := (others => '0');
    signal wet_r     : signed(23 downto 0) := (others => '0');
    signal out_valid : std_logic;
    signal out_l     : signed(23 downto 0);
    signal out_r     : signed(23 downto 0);
    signal rd_addr   : natural range 0 to SEG_WORDS - 1;
    signal rd_data   : signed(31 downto 0) := (others => '0');
    signal coefs     : coef_arr := (others => 0);
    signal n_valid   : natural := 0;
begin
    clk <= not clk after CLK_PERIOD / 2;

    dut : entity work.dry_mix
        generic map (NWORDS => SEG_WORDS, FRAC => 28)
        port map (
            clk => clk, rst => rst, in_valid => in_valid, dry_in => dry_in,
            wet_l => wet_l, wet_r => wet_r, out_valid => out_valid, out_l => out_l, out_r => out_r,
            rd_addr => rd_addr, rd_data => rd_data);

    -- coef_ram stand-in: registered read, one clock of latency
    coef_rom : process (clk)
    begin
        if rising_edge(clk) then
            rd_data <= to_signed(coefs(rd_addr), 32);
            if out_valid = '1' then
                n_valid <= n_valid + 1;
            end if;
        end if;
    end process;

    watchdog : process
    begin
        wait for 1 ms;
        report "TEST FAILED (watchdog timeout)";
        std.env.finish;
    end process;

    stim : process
        variable errs, checks, y_errs, seg, clks, max_seen : natural := 0;
        variable c : coef_arr;

        procedure check(cond : boolean; what : string) is
        begin
            checks := checks + 1;
            if not cond then
                errs := errs + 1;
                report "CHECK FAILED: " & what severity error;
            end if;
        end procedure;
    begin
        wait for 100 ns;
        wait until rising_edge(clk);
        rst <= '0';
        wait until rising_edge(clk);

        seg := 0;
        for n in 0 to N_SAMPLES - 1 loop
            -- load segment seg's words before its first sample
            if (n = 0) or (n = SEG_END(seg)) then
                if n /= 0 then seg := seg + 1; end if;
                for i in 0 to SEG_WORDS - 1 loop
                    c(i) := SEG_COEFS(seg * SEG_WORDS + i);
                end loop;
                coefs <= c;
            end if;

            for i in 0 to n mod 3 loop
                wait until rising_edge(clk);
            end loop;
            dry_in   <= to_signed(VEC_DRY(n), 24);
            wet_l    <= to_signed(VEC_WET_L(n), 24);
            wet_r    <= to_signed(VEC_WET_R(n), 24);
            in_valid <= '1';
            wait until rising_edge(clk);
            in_valid <= '0';
            dry_in   <= (others => 'X');                         -- must have been captured
            wet_l    <= (others => 'X');
            wet_r    <= (others => 'X');
            clks := 0;
            loop
                wait until rising_edge(clk);
                clks := clks + 1;
                exit when out_valid = '1' or clks > 100;
            end loop;
            if clks > max_seen then max_seen := clks; end if;

            if to_integer(out_l) /= VEC_L(n) or to_integer(out_r) /= VEC_R(n) then
                if y_errs < 10 then
                    report "sample " & integer'image(n) & " (segment " & integer'image(seg) & "): got "
                         & integer'image(to_integer(out_l)) & "/" & integer'image(to_integer(out_r))
                         & ", expected " & integer'image(VEC_L(n)) & "/" & integer'image(VEC_R(n));
                end if;
                y_errs := y_errs + 1;
            end if;
        end loop;
        wait until rising_edge(clk);
        wait until rising_edge(clk);

        check(seg = N_SEGS - 1, "all " & integer'image(N_SEGS) & " segments played");
        check(y_errs = 0, integer'image(y_errs) & " of " & integer'image(N_SAMPLES)
                          & " samples differ from the C model");
        check(n_valid = N_SAMPLES, "one out_valid per sample (" & integer'image(n_valid) & ")");
        check(max_seen <= MAX_CLKS, "a sample takes " & integer'image(max_seen) & " clocks (<= "
                                    & integer'image(MAX_CLKS) & ")");

        if errs = 0 then
            report "TEST PASSED (" & integer'image(checks) & " checks, " & integer'image(N_SAMPLES)
                   & " samples in " & integer'image(N_SEGS) & " segments bit-exact with the C model, "
                   & integer'image(max_seen) & " clocks per sample)";
        else
            report "TEST FAILED (" & integer'image(errs) & "/" & integer'image(checks) & " checks failed)";
        end if;
        std.env.finish;
    end process;
end architecture;
