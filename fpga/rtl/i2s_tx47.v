// I2S transmitter, fs = 46.875 kHz, 64 BCK per frame (Philips format, 16-bit
// samples MSB first). Every clock is an integer division of clk = 36 MHz, so
// there is no BCK jitter:
//   BCK  = clk / 12  = 3.000 MHz (half bit = 6 clocks)
//   LRCK = clk / 768 = 46.875 kHz
//   MCLK = clk / 3   = 12.000 MHz = 256 fs (50% duty, built from both clock edges)
// MCLK is synchronous to BCK/LRCK, so a PCM5102A can use it as SCK (256 fs).
// It is not routed to a pin yet: until then tie the DAC's SCK low (PLL mode).
module i2s_tx47 (
    input  wire        clk,
    input  wire        rst,
    input  wire [15:0] left,
    input  wire [15:0] right,
    output reg         bck,
    output reg         lrck,
    output reg         sdata,
    output wire        mclk,
    output reg         frame_tick   // 1 clk pulse when left/right are latched
);

reg  [2:0]  div;        // 0..5
reg  [6:0]  hcnt;       // half-bit counter, even = falling edge (bit start)
reg  [15:0] sh;
reg  [15:0] right_hold;

wire        edge_ev = (div == 3'd5);
wire [6:0]  hnext   = hcnt + 7'd1;
wire [5:0]  b       = hnext[6:1];       // bit slot that starts at this falling edge

always @(posedge clk) begin
    if (rst) begin
        div        <= 3'd0;
        hcnt       <= 7'd127;
        bck        <= 1'b0;
        lrck       <= 1'b0;
        sdata      <= 1'b0;
        sh         <= 16'd0;
        right_hold <= 16'd0;
        frame_tick <= 1'b0;
    end else begin
        frame_tick <= 1'b0;
        div <= edge_ev ? 3'd0 : div + 3'd1;
        if (edge_ev) begin
            hcnt <= hnext;
            if (hnext[0]) begin
                bck <= 1'b1;                    // rising edge: DAC samples
            end else begin
                bck  <= 1'b0;                   // falling edge: update outputs
                lrck <= b[5];                   // low = left (slots 0..31)
                if (b == 6'd0) begin
                    sh         <= left;
                    right_hold <= right;
                    sdata      <= 1'b0;         // I2S one-bit delay slot
                    frame_tick <= 1'b1;
                end else if (b == 6'd32) begin
                    sh    <= right_hold;
                    sdata <= 1'b0;
                end else if ((b >= 6'd1 && b <= 6'd16) || (b >= 6'd33 && b <= 6'd48)) begin
                    sdata <= sh[15];
                    sh    <= {sh[14:0], 1'b0};
                end else begin
                    sdata <= 1'b0;
                end
            end
        end
    end
end

// MCLK = clk / 3 with 50% duty: a 1-clock pulse every 3 clocks, ORed with the
// same pulse delayed by half a clock -> high for 1.5 of 3 clocks.
reg [1:0] m3;
reg       mp, mn;
always @(posedge clk) begin
    m3 <= (m3 == 2'd2) ? 2'd0 : m3 + 2'd1;
    mp <= (m3 == 2'd2);
end
always @(negedge clk) mn <= mp;
assign mclk = mp | mn;

endmodule
