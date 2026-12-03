// I2S transmitter (Philips format, 32 BCK per channel, 16-bit samples MSB first).
// BCK = clk / 9 = 4.000 MHz, LRCK = BCK / 64 = 62.5 kHz = OPM sample rate.
// Intended for PCM5102A-type DACs using their internal PLL (SCK tied low).
module i2s_tx (
    input  wire        clk,
    input  wire        rst,
    input  wire [15:0] left,
    input  wire [15:0] right,
    output reg         bck,
    output reg         lrck,
    output reg         sdata
);

reg [3:0]  div;     // 0..8
reg [5:0]  bitcnt;  // position in the 64-bit frame
reg [31:0] shreg;   // {left, right} snapshot for the current frame
reg [15:0] right_hold;

always @(posedge clk) begin
    if (rst) begin
        div        <= 4'd0;
        bitcnt     <= 6'd0;
        bck        <= 1'b0;
        lrck       <= 1'b0;
        sdata      <= 1'b0;
        shreg      <= 32'd0;
        right_hold <= 16'd0;
    end else begin
        div <= (div == 4'd8) ? 4'd0 : div + 4'd1;
        if (div == 4'd4) bck <= 1'b1;            // rising edge: DAC samples
        if (div == 4'd8) begin                   // falling edge: update outputs
            bck    <= 1'b0;
            bitcnt <= bitcnt + 6'd1;
            // LRCK leads the MSB by one BCK (I2S); low = left
            lrck   <= (bitcnt >= 6'd30) && (bitcnt <= 6'd61);
            case (bitcnt)
                6'd63: begin                     // frame boundary: latch both channels
                    shreg      <= {left[14:0], 17'd0};
                    right_hold <= right;
                    sdata      <= left[15];
                end
                6'd31: begin
                    shreg <= {right_hold[14:0], 17'd0};
                    sdata <= right_hold[15];
                end
                default: begin
                    sdata <= shreg[31];
                    shreg <= {shreg[30:0], 1'b0};
                end
            endcase
        end
    end
end

endmodule
