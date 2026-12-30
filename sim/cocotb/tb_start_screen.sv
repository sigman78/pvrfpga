// Simulation top for test_start_screen.py: rtl/video/start_screen.sv and a memory that takes its words when it likes. The memory is kept here, as
// looking at every word from Python would take minutes. At the end it is written to a file.
module tb_start_screen #(
    parameter logic [23:0] BASE = 24'hF80000
) (
    input  logic        clk,
    input  logic        rst,
    input  logic [7:0]  often,      // of 256 clocks, in so many a word is taken
    input  logic        save,       // write the memory to start_screen.hex
    output logic        busy,
    output int unsigned words,      // taken since the reset
    output int unsigned errors      // a word outside of the picture, a second one for the same pixel, a request that changed while it waited
);
    logic        req_valid, req_ready;
    logic [23:0] req_addr;
    logic [15:0] req_wdata;

    start_screen #(.AW(24), .BASE(BASE)) dut (.*);

    logic [16:0] mem [1 << 19];     // bit 16: nothing was written
    logic [31:0] random;
    logic        waited;
    logic [39:0] was;

    assign req_ready = req_valid && random[7:0] < often;

    always_ff @(posedge clk) begin
        random <= random == '0 ? 32'h1234_5678 : {random[30:0], random[31] ^ random[21] ^ random[1] ^ random[0]};
        waited <= req_valid && !req_ready && !rst;
        was    <= {req_addr, req_wdata};
        if (rst) begin
            words  <= 0;
            errors <= 0;
            for (int i = 0; i < 1 << 19; i++) mem[i] <= 17'h10000;
        end else begin
            if (waited && !(req_valid && was == {req_addr, req_wdata})) errors <= errors + 1;
            if (req_valid && !busy) errors <= errors + 1;
            if (req_valid && req_ready) begin
                words <= words + 1;
                mem[req_addr[18:0]] <= {1'b0, req_wdata};
                if (req_addr[23:19] != BASE[23:19] || req_addr[9:0] >= 640 || req_addr[18:10] >= 480 || !mem[req_addr[18:0]][16]) errors <= errors + 1;
            end
        end
        if (save) $writememh("start_screen.hex", mem);
    end
endmodule
