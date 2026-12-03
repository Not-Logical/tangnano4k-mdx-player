// Tang Nano 4K MDX player: Cortex-M3 (EMPU) + IKAOPM (YM2151) + 48 kHz I2S output.
module top (
    input  wire clk27,      // 27 MHz oscillator
    input  wire key1_n,     // S1, active low (on-board)
    input  wire key2_n,     // S2, active low (on-board)
    input  wire [3:0] sw_n, // external switches to GND, internal pull-ups
    output wire led,
    output wire uart_tx,    // debug log (TX only)
    // M3 GPIO (bit-banged by firmware)
    inout  wire oled_scl,   // GPIO0  open-drain
    inout  wire oled_sda,   // GPIO1  open-drain
    output wire sd_clk,     // GPIO2
    output wire sd_mosi,    // GPIO3
    input  wire sd_miso,    // GPIO4
    output wire sd_cs_n,    // GPIO5
    output wire sram_sck,   // GPIO6
    output wire sram_si,    // GPIO7
    input  wire sram_so,    // GPIO8
    output wire [3:0] sram_cs_n, // GPIO9..12
    output wire i2s_bck,
    output wire i2s_lrck,
    output wire i2s_data
);

//------------------------------------------------------------------
// Clock / reset
//------------------------------------------------------------------
wire clk;       // 36 MHz
wire pll_lock;
clkgen u_clkgen (.clk27(clk27), .clk36(clk), .lock(pll_lock));

reg [15:0] por_cnt = 16'd0;
reg        rst = 1'b1;
always @(posedge clk) begin
    if (!pll_lock) begin
        por_cnt <= 16'd0;
        rst     <= 1'b1;
    end else if (!por_cnt[15]) begin
        por_cnt <= por_cnt + 16'd1;
        rst     <= 1'b1;
    end else begin
        rst     <= 1'b0;
    end
end

// phiM clock enable: 36 MHz / 9 = 4.000 MHz (same as the X68000's OPM clock)
reg [3:0] phim_div = 4'd0;
always @(posedge clk) phim_div <= (phim_div == 4'd8) ? 4'd0 : phim_div + 4'd1;
wire phim_pcen_n = (phim_div != 4'd0);

//------------------------------------------------------------------
// Keys (synchronised, 1 = pressed)
//------------------------------------------------------------------
reg [5:0] key_s0, key_s1;
always @(posedge clk) begin
    key_s0 <= {~sw_n, ~key2_n, ~key1_n};
    key_s1 <= key_s0;
end

//------------------------------------------------------------------
// Cortex-M3
//------------------------------------------------------------------
wire [15:0] gpio_in, gpio_out, gpio_oe;
// I2C lines: firmware keeps gpioout = 0 and toggles the output enable
assign oled_scl = gpio_oe[0] ? gpio_out[0] : 1'bz;
assign oled_sda = gpio_oe[1] ? gpio_out[1] : 1'bz;
// Push-pull outputs are only active once firmware sets OUTEN; until then the
// chip selects stay high (deselected) and clocks/data stay low.
assign sd_clk    = gpio_oe[2] & gpio_out[2];
assign sd_mosi   = gpio_oe[3] & gpio_out[3];
assign sd_cs_n   = ~gpio_oe[5] | gpio_out[5];
assign sram_sck  = gpio_oe[6] & gpio_out[6];
assign sram_si   = gpio_oe[7] & gpio_out[7];
assign sram_cs_n = ~gpio_oe[12:9] | gpio_out[12:9];
assign gpio_in   = {3'b000, gpio_out[12:9], sram_so, gpio_out[7:5], sd_miso, gpio_out[3:2], oled_sda, oled_scl};

wire        hsel, hwrite, hreadymux;
wire [31:0] haddr, hwdata, hrdata;
wire [1:0]  htrans;
wire        hreadyout, hresp;

Gowin_EMPU_Top u_mcu (
    .sys_clk          (clk),
    .uart0_rxd        (1'b1),
    .gpioin           (gpio_in),
    .gpioout          (gpio_out),
    .gpioouten        (gpio_oe),
    .uart0_txd        (uart_tx),
    .master_hclk      (),
    .master_hrst      (),
    .master_hsel      (hsel),
    .master_haddr     (haddr),
    .master_htrans    (htrans),
    .master_hwrite    (hwrite),
    .master_hsize     (),
    .master_hburst    (),
    .master_hprot     (),
    .master_hmemattr  (),
    .master_hexreq    (),
    .master_hmaster   (),
    .master_hwdata    (hwdata),
    .master_hmastlock (),
    .master_hreadymux (hreadymux),
    .master_hauser    (),
    .master_hwuser    (),
    .master_hrdata    (hrdata),
    .master_hreadyout (hreadyout),
    .master_hresp     (hresp),
    .master_hexresp   (1'b0),
    .master_hruser    (3'b000),
    .reset_n          (~rst)
);

//------------------------------------------------------------------
// OPM bus bridge
//------------------------------------------------------------------
wire        opm_ic_n, opm_cs_n, opm_wr_n, opm_a0, opm_irq_n;
wire [7:0]  opm_din, opm_dout;
wire        mute, ctrl_led;
wire [2:0]  atten;
reg  signed [15:0] snd_l, snd_r;
wire        smp_l, smp_r;
wire signed [15:0] out_l, out_r;

opm_bus u_bus (
    .clk        (clk),
    .rst        (rst),
    .hsel       (hsel),
    .haddr      (haddr),
    .htrans     (htrans),
    .hwrite     (hwrite),
    .hready     (hreadymux),
    .hwdata     (hwdata),
    .hrdata     (hrdata),
    .hreadyout  (hreadyout),
    .hresp      (hresp),
    .opm_ic_n   (opm_ic_n),
    .opm_cs_n   (opm_cs_n),
    .opm_wr_n   (opm_wr_n),
    .opm_a0     (opm_a0),
    .opm_din    (opm_din),
    .opm_dout   (opm_dout),
    .opm_irq_n  (opm_irq_n),
    .keys       (key_s1),
    .sample_tick(smp_l),
    .sample_lr  ({out_r, out_l}),
    .led        (ctrl_led),
    .mute       (mute),
    .atten      (atten)
);

assign led = ~ctrl_led;     // on-board LED is active low

//------------------------------------------------------------------
// YM2151
//------------------------------------------------------------------
wire signed [15:0] opm_l, opm_r;

IKAOPM #(
    .FULLY_SYNCHRONOUS (1),
    .FAST_RESET        (0),
    .USE_BRAM          (0)
) u_opm (
    .i_EMUCLK        (clk),
    .i_phiM_PCEN_n   (phim_pcen_n),
    .i_IC_n          (opm_ic_n),
    .o_phi1          (),
    .i_CS_n          (opm_cs_n),
    .i_RD_n          (1'b1),
    .i_WR_n          (opm_wr_n),
    .i_A0            (opm_a0),
    .i_D             (opm_din),
    .o_D             (opm_dout),
    .o_D_OE          (),
    .o_CT1           (),
    .o_CT2           (),
    .o_IRQ_n         (opm_irq_n),
    .o_SH1           (),
    .o_SH2           (),
    .o_SO            (),
    .o_EMU_R_SAMPLE  (smp_r),
    .o_EMU_R_EX      (),
    .o_EMU_R         (opm_r),
    .o_EMU_L_SAMPLE  (smp_l),
    .o_EMU_L_EX      (),
    .o_EMU_L         (opm_l)
);

// Latch both channels on the left strobe (IKAOPM never updates both at once),
// then hand the pair to the resampler one clock later.
reg in_tick;
always @(posedge clk) begin
    if (rst) begin
        snd_l   <= 16'sd0;
        snd_r   <= 16'sd0;
        in_tick <= 1'b0;
    end else begin
        if (smp_l) snd_l <= opm_l;
        if (smp_r) snd_r <= opm_r;
        in_tick <= smp_l;
    end
end

//------------------------------------------------------------------
// 62.5 kHz -> 48 kHz resampler and I2S output
//------------------------------------------------------------------
wire signed [15:0] rs_l, rs_r;
wire               frame_tick;

resampler u_rs (
    .clk      (clk),
    .rst      (rst),
    .in_tick  (in_tick),
    .in_l     (snd_l),
    .in_r     (snd_r),
    .out_tick (frame_tick),
    .out_l    (rs_l),
    .out_r    (rs_r)
);

assign out_l = mute ? 16'sd0 : (rs_l >>> atten);
assign out_r = mute ? 16'sd0 : (rs_r >>> atten);

i2s_tx48 u_i2s (
    .clk        (clk),
    .rst        (rst),
    .left       (out_l),
    .right      (out_r),
    .bck        (i2s_bck),
    .lrck       (i2s_lrck),
    .sdata      (i2s_data),
    .frame_tick (frame_tick)
);

endmodule
