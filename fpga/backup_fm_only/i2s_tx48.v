// I2S transmitter, 48 kHz, 64 BCK per frame (Philips format, 16-bit samples MSB first).
//
// clk = 36 MHz is not an integer multiple of BCK = 3.072 MHz, so BCK edges are
// produced by a fractional accumulator: 128 half-bit edges per 750 clocks, i.e. edges
// are 5 or 6 clocks apart (BCK jitter <= 1 clk = 27.8 ns). The pattern repeats every
// frame and the frame period is exactly 750 clocks = 48.000 kHz.
// (27 MHz cannot be turned into a 48 kHz-family clock by the PLLVR: PFD must be >= 3 MHz.)
// Intended for PCM5102A-type DACs using their internal PLL (SCK tied low).
module i2s_tx48 (
    input  wire        clk,
    input  wire        rst,
    input  wire [15:0] left,
    input  wire [15:0] right,
    output reg         bck,
    output reg         lrck,
    output reg         sdata,
    output reg         frame_tick   // 1 clk pulse when left/right are latched
);

reg  [9:0]  acc;        // 0..749
reg  [6:0]  hcnt;       // half-bit counter, even = falling edge (bit start)
reg  [15:0] sh;
reg  [15:0] right_hold;

wire [10:0] acc_next = {1'b0, acc} + 11'd128;
wire        edge_ev  = (acc_next >= 11'd750);
wire [6:0]  hnext    = hcnt + 7'd1;
wire [5:0]  b        = hnext[6:1];      // bit slot that starts at this falling edge

always @(posedge clk) begin
    if (rst) begin
        acc        <= 10'd0;
        hcnt       <= 7'd127;
        bck        <= 1'b0;
        lrck       <= 1'b0;
        sdata      <= 1'b0;
        sh         <= 16'd0;
        right_hold <= 16'd0;
        frame_tick <= 1'b0;
    end else begin
        frame_tick <= 1'b0;
        acc <= edge_ev ? acc_next[9:0] - 10'd750 : acc_next[9:0];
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

endmodule
