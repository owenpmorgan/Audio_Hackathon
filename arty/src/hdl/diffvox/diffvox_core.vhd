-- diffvox_core.vhd - the DiffVox effects chain, without the audio pins.
--
-- The I2S (Pmod line in/out) wrapper drives sample_tick once per sample with audio_in,
-- and takes audio_out_l/r when out_valid pulses. Mono in, stereo out, as DiffVox.
--
-- Built so far:   UART -> coef_loader -> coef_ram -> PEQ (6 biquads) -> ping-pong delay
--                 -> mix (dry pan + delay)
-- To come:        COMP before the split, FDN reverb (into the mix, fed by x + send * delay)
--
-- The mix follows DiffVox's SendFXsAndSum: out = Panning(x) + delay(x) [+ FDN later], with x
-- the PEQ output. About 90 clocks per sample (PEQ ~50, delay ~35, mix 5). Power-up
-- coefficients: PEQ passthrough, delay silent (all gains 0) and the dry signal at DiffVox's
-- centre pan (1.0 on both channels), so out_l = out_r = audio_in, with no added latency.

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
use work.coef_map_pkg.all;

entity diffvox_core is
    generic (
        CLKS_PER_BIT : positive := 108;                    -- 921600 baud at 100 MHz
        TIMEOUT_CLKS : positive := 100_000
    );
    port (
        clk         : in  std_logic;                       -- 100 MHz
        rst         : in  std_logic;
        uart_rx_i   : in  std_logic;                       -- from the Pi
        uart_tx_o   : out std_logic;                       -- ACK / NAK to the Pi
        sample_tick : in  std_logic;                       -- one clk per sample (fs)
        audio_in    : in  signed(23 downto 0);
        out_valid   : out std_logic;
        audio_out_l : out signed(23 downto 0);
        audio_out_r : out signed(23 downto 0);
        frames_ok   : out unsigned(15 downto 0)
    );
end entity;

architecture rtl of diffvox_core is
    signal rx_byte  : std_logic_vector(7 downto 0);
    signal rx_valid : std_logic;
    signal tx_start : std_logic;
    signal tx_byte  : std_logic_vector(7 downto 0);

    signal wr_en    : std_logic;
    signal wr_addr  : natural range 0 to TOTAL_WORDS - 1;
    signal wr_data  : std_logic_vector(31 downto 0);
    signal bank     : std_logic;

    signal peq_addr : natural range 0 to PEQ_WORDS - 1;
    signal peq_coef : signed(31 downto 0);
    signal peq_out  : signed(23 downto 0);
    signal peq_vld  : std_logic;

    signal dly_addr : natural range 0 to DELAY_WORDS - 1;
    signal dly_coef : signed(31 downto 0);
    signal dly_vld  : std_logic;
    signal dly_l    : signed(23 downto 0);
    signal dly_r    : signed(23 downto 0);

    signal mix_addr : natural range 0 to MIX_WORDS - 1;
    signal mix_coef : signed(31 downto 0);

    constant ONE : integer := 2 ** COEF_FRAC;

    function peq_init return integer_vector is
        variable v : integer_vector(0 to PEQ_WORDS - 1) := (others => 0);
    begin
        for i in 0 to PEQ_WORDS / 5 - 1 loop
            v(5 * i) := ONE;                                -- b0 = 1.0
        end loop;
        return v;
    end function;

    function delay_init return integer_vector is
        variable v : integer_vector(0 to DELAY_WORDS - 1) := (others => 0);
    begin
        v(0) := 1;                                          -- D = 1, no feedback, gains 0
        return v;
    end function;

    function mix_init return integer_vector is
        variable v : integer_vector(0 to MIX_WORDS - 1) := (others => 0);
    begin
        v(1) := ONE;                                        -- dry gDL = 1.0 (centre pan)
        v(2) := ONE;                                        -- dry gDR = 1.0
        return v;
    end function;
begin
    -- ---------------------------------------------------------------- coefficients in
    u_rx : entity work.uart_rx
        generic map (CLKS_PER_BIT => CLKS_PER_BIT)
        port map (clk => clk, rst => rst, rx => uart_rx_i, byte_out => rx_byte, byte_valid => rx_valid);

    u_tx : entity work.uart_tx
        generic map (CLKS_PER_BIT => CLKS_PER_BIT)
        port map (clk => clk, rst => rst, start => tx_start, byte_in => tx_byte, tx => uart_tx_o, busy => open);

    u_loader : entity work.coef_loader
        generic map (TIMEOUT_CLKS => TIMEOUT_CLKS)
        port map (
            clk => clk, rst => rst, rx_byte => rx_byte, rx_valid => rx_valid,
            sample_tick => sample_tick,
            wr_en => wr_en, wr_addr => wr_addr, wr_data => wr_data, active_bank => bank,
            tx_start => tx_start, tx_byte => tx_byte, frames_ok => frames_ok);

    -- ---------------------------------------------------------------- PEQ
    u_peq_coefs : entity work.coef_ram
        generic map (BASE => PEQ_BASE, NWORDS => PEQ_WORDS, INIT => peq_init)
        port map (
            clk => clk, wr_en => wr_en, wr_addr => wr_addr, wr_data => wr_data,
            active_bank => bank, rd_addr => peq_addr, rd_data => peq_coef);

    u_peq : entity work.biquad_cascade
        generic map (N_STAGES => 6, FRAC => COEF_FRAC)
        port map (
            clk => clk, rst => rst, in_valid => sample_tick, x_in => audio_in,
            out_valid => peq_vld, y_out => peq_out, rd_addr => peq_addr, rd_data => peq_coef);

    -- ---------------------------------------------------------------- ping-pong delay
    u_dly_coefs : entity work.coef_ram
        generic map (BASE => DELAY_BASE, NWORDS => DELAY_WORDS, INIT => delay_init)
        port map (
            clk => clk, wr_en => wr_en, wr_addr => wr_addr, wr_data => wr_data,
            active_bank => bank, rd_addr => dly_addr, rd_data => dly_coef);

    u_dly : entity work.pingpong_delay
        generic map (D_MAX => DELAY_MAX_SAMPLES, FRAC => COEF_FRAC)
        port map (
            clk => clk, rst => rst, in_valid => peq_vld, x_in => peq_out,
            out_valid => dly_vld, out_l => dly_l, out_r => dly_r,
            rd_addr => dly_addr, rd_data => dly_coef);

    -- ---------------------------------------------------------------- mix
    -- peq_out holds this sample's PEQ output until the next sample's PEQ finishes, so it is
    -- still valid when the delay answers.
    u_mix_coefs : entity work.coef_ram
        generic map (BASE => MIX_BASE, NWORDS => MIX_WORDS, INIT => mix_init)
        port map (
            clk => clk, wr_en => wr_en, wr_addr => wr_addr, wr_data => wr_data,
            active_bank => bank, rd_addr => mix_addr, rd_data => mix_coef);

    u_mix : entity work.dry_mix
        generic map (NWORDS => MIX_WORDS, FRAC => COEF_FRAC)
        port map (
            clk => clk, rst => rst, in_valid => dly_vld, dry_in => peq_out,
            wet_l => dly_l, wet_r => dly_r,
            out_valid => out_valid, out_l => audio_out_l, out_r => audio_out_r,
            rd_addr => mix_addr, rd_data => mix_coef);
end architecture;
