// Second-order 1-bit delta-sigma modulator (two cascaded integrators, unit feedback).
// Runs at the system clock (36 MHz, ~576x oversampling of the 62.5 kHz OPM rate).
// Feedback magnitude is 2^16, so a full-scale 16-bit input is only half of the
// quantiser range, which keeps the loop stable (verified in a numeric model:
// integrator peaks stay below 2^19 for full-scale sine input).
// Add an RC low-pass (e.g. 1 kOhm + 10 nF, fc ~ 16 kHz) on the output pin.
module dsm2 (
    input  wire               clk,
    input  wire               rst,
    input  wire signed [15:0] din,
    output reg                dout
);

localparam signed [23:0] FB = 24'sd65536;

reg signed [23:0] i1, i2;
wire signed [23:0] fb = dout ? FB : -FB;
wire signed [23:0] i1_next = i1 + {{8{din[15]}}, din} - fb;
wire signed [23:0] i2_next = i2 + i1_next - fb;

always @(posedge clk) begin
    if (rst) begin
        i1   <= 24'sd0;
        i2   <= 24'sd0;
        dout <= 1'b0;
    end else begin
        i1   <= i1_next;
        i2   <= i2_next;
        dout <= ~i2_next[23];
    end
end

endmodule
