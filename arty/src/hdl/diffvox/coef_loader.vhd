-- coef_loader.vhd - parse coefficient frames from the Pi and manage the bank swap.
--
-- Frame (see sw/diffvox/diffvox_pack.py, all little-endian):
--   A5 5A | version u8 | nwords u16 | nwords x s32 | checksum u32 (sum of words mod 2^32)
--
-- Payload words are written, as they complete, into the INACTIVE bank of every coef_ram
-- (wr_en / wr_addr / wr_data are broadcast; each coef_ram picks out its own range). The
-- active bank is what the audio engines read, so a half-received or corrupt frame never
-- reaches the audio. When the checksum matches, the swap is armed and happens on the next
-- sample_tick, so every engine switches to the new coefficients on the same sample.
-- Replies 0x06 (ACK) for a good frame, 0x15 (NAK) for a bad version, length or checksum.
-- A gap of more than TIMEOUT_CLKS between bytes mid-frame drops the frame (resync).

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
use work.coef_map_pkg.all;

entity coef_loader is
    generic (TIMEOUT_CLKS : positive := 100_000);            -- 1 ms at 100 MHz
    port (
        clk         : in  std_logic;
        rst         : in  std_logic;
        rx_byte     : in  std_logic_vector(7 downto 0);
        rx_valid    : in  std_logic;
        sample_tick : in  std_logic;
        -- to every coef_ram
        wr_en       : out std_logic;
        wr_addr     : out natural range 0 to TOTAL_WORDS - 1;
        wr_data     : out std_logic_vector(31 downto 0);
        active_bank : out std_logic;
        -- reply
        tx_start    : out std_logic;
        tx_byte     : out std_logic_vector(7 downto 0);
        -- status, e.g. for an LED
        frames_ok   : out unsigned(15 downto 0)
    );
end entity;

architecture rtl of coef_loader is
    type state_t is (SYNC0, SYNC1, VER, LEN0, LEN1, PAYLOAD, CHECK);
    signal state    : state_t := SYNC0;
    signal ver_ok   : std_logic := '0';
    signal nwords   : unsigned(15 downto 0) := (others => '0');
    signal word     : std_logic_vector(31 downto 0) := (others => '0');
    signal byte_i   : natural range 0 to 3 := 0;               -- byte within the word
    signal word_i   : natural range 0 to TOTAL_WORDS := 0;     -- words received
    signal sum      : unsigned(31 downto 0) := (others => '0');
    signal timeout  : natural range 0 to TIMEOUT_CLKS := 0;
    signal pending  : std_logic := '0';                        -- good frame waiting for a tick
    signal bank     : std_logic := '0';
    signal n_ok     : unsigned(15 downto 0) := (others => '0');

    constant ACK : std_logic_vector(7 downto 0) := x"06";
    constant NAK : std_logic_vector(7 downto 0) := x"15";
begin
    process (clk)
        variable w : std_logic_vector(31 downto 0);
    begin
        if rising_edge(clk) then
            wr_en    <= '0';
            tx_start <= '0';

            if rst = '1' then
                state   <= SYNC0;
                pending <= '0';
                bank    <= '0';
                n_ok    <= (others => '0');
            else
                -- The swap: on a sample boundary, so all engines change together.
                if pending = '1' and sample_tick = '1' then
                    bank    <= not bank;
                    pending <= '0';
                end if;

                -- Mid-frame timeout.
                if state = SYNC0 or rx_valid = '1' then
                    timeout <= 0;
                elsif timeout = TIMEOUT_CLKS then
                    state   <= SYNC0;
                    timeout <= 0;
                else
                    timeout <= timeout + 1;
                end if;

                if rx_valid = '1' then
                    case state is
                        when SYNC0 =>
                            -- Don't start a new frame until the last one has been swapped in
                            -- (at most one sample period), or it would overwrite the bank
                            -- that's about to go live.
                            if rx_byte = x"A5" and pending = '0' then
                                state <= SYNC1;
                            end if;

                        when SYNC1 =>
                            if rx_byte = x"5A" then
                                state <= VER;
                            elsif rx_byte /= x"A5" then
                                state <= SYNC0;
                            end if;

                        when VER =>
                            if unsigned(rx_byte) = FRAME_VERSION then
                                ver_ok <= '1';
                            else
                                ver_ok <= '0';
                            end if;
                            state <= LEN0;

                        when LEN0 =>
                            nwords(7 downto 0) <= unsigned(rx_byte);
                            state <= LEN1;

                        when LEN1 =>
                            nwords(15 downto 8) <= unsigned(rx_byte);
                            if ver_ok = '1' and unsigned(rx_byte) & nwords(7 downto 0) = TOTAL_WORDS then
                                state  <= PAYLOAD;
                                byte_i <= 0;
                                word_i <= 0;
                                sum    <= (others => '0');
                            else
                                tx_byte  <= NAK;              -- wrong version or length:
                                tx_start <= '1';              -- don't try to read it
                                state    <= SYNC0;
                            end if;

                        when PAYLOAD =>
                            w := rx_byte & word(31 downto 8);  -- little-endian: shift in from the top
                            word <= w;
                            if byte_i = 3 then
                                byte_i  <= 0;
                                wr_en   <= '1';
                                wr_addr <= word_i;
                                wr_data <= w;
                                sum     <= sum + unsigned(w);
                                if word_i = TOTAL_WORDS - 1 then
                                    state <= CHECK;
                                end if;
                                word_i <= word_i + 1;
                            else
                                byte_i <= byte_i + 1;
                            end if;

                        when CHECK =>
                            w := rx_byte & word(31 downto 8);
                            word <= w;
                            if byte_i = 3 then
                                state    <= SYNC0;
                                tx_start <= '1';
                                if unsigned(w) = sum then
                                    pending <= '1';
                                    n_ok    <= n_ok + 1;
                                    tx_byte <= ACK;
                                else
                                    tx_byte <= NAK;
                                end if;
                            else
                                byte_i <= byte_i + 1;
                            end if;
                    end case;
                end if;
            end if;
        end if;
    end process;

    active_bank <= bank;
    frames_ok   <= n_ok;
end architecture;
