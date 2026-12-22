// A queue whose words come in two parts, the second some clocks after the
// first: one clock, valid/ready at the output.
//
// `early_data` goes in with early_valid, `late_data` with late_valid, each
// in the order of the words; a word's late part comes after its early one, not in
// the same clock. The word is offered (both parts, out_valid) once it is
// whole. Otherwise this is fifo_sync.sv.
//
// It is for a value that takes a few clocks to work out from the rest of its word: the rest need not wait for it in
// registers. Two queues side by side would do the same, but each has to know whether the other has a word, and that was the
// slow path of the design (docs/hist/2026-12-22-second-level.md). Here there is one read pointer and one out_valid.
//
// There is no in_ready: who writes counts the words and stops in time.
module fifo_late #(
    parameter int unsigned EARLY = 8,   // width of the first part
    parameter int unsigned LATE  = 4,   // and of the second
    parameter int unsigned DEPTH = 16   // power of two, at least 2
) (
    input  logic             clk,
    input  logic             rst,       // synchronous, active high

    input  logic [EARLY-1:0] early_data,
    input  logic             early_valid,
    input  logic [LATE-1:0]  late_data,
    input  logic             late_valid,

    output logic [EARLY-1:0] out_early,
    output logic [LATE-1:0]  out_late,
    output logic             out_valid,
    input  logic             out_ready
);
    localparam int unsigned AW = $clog2(DEPTH);

    if (DEPTH < 2 || DEPTH != (1 << AW)) begin : g_check
        $error("fifo_late: DEPTH must be a power of two, at least 2");
    end

    logic [EARLY-1:0] early_mem [DEPTH];
    logic [LATE-1:0]  late_mem  [DEPTH];

    // Pointers carry one bit more than the address, as in fifo_sync.sv.
    // Whole words are those from rd_ptr to late_ptr.
    logic [AW:0] early_ptr, late_ptr, rd_ptr;

    wire         pop         = out_valid && out_ready;
    wire  [AW:0] rd_ptr_next = rd_ptr + (AW + 1)'(pop);

    always_ff @(posedge clk) begin
        if (early_valid) early_mem[early_ptr[AW-1:0]] <= early_data;
        if (late_valid)  late_mem[late_ptr[AW-1:0]]   <= late_data;
        out_early <= early_mem[rd_ptr_next[AW-1:0]];
        out_late  <= late_mem[rd_ptr_next[AW-1:0]];
    end

    always_ff @(posedge clk) begin
        if (rst) begin
            early_ptr <= '0;
            late_ptr  <= '0;
            rd_ptr    <= '0;
            out_valid <= 1'b0;
        end else begin
            early_ptr <= early_ptr + (AW + 1)'(early_valid);
            late_ptr  <= late_ptr + (AW + 1)'(late_valid);
            rd_ptr    <= rd_ptr_next;
            // Compared with late_ptr before this clock's write, which can
            // be read only from the next clock on.
            out_valid <= (late_ptr != rd_ptr_next);
        end
    end

    wire [AW:0] count   = early_ptr - rd_ptr;       // words of which there is any part
    wire [AW:0] waiting = early_ptr - late_ptr;     // of them without their late part
    /* verilator lint_off UNUSEDSIGNAL */
    wire        unused = &{1'b0, count, waiting};
    /* verilator lint_on UNUSEDSIGNAL */

`ifndef SYNTHESIS
`ifndef FORMAL
    always_ff @(posedge clk) begin
        if (!rst) begin
            assert (!(early_valid && count == (AW + 1)'(DEPTH)))
                else $error("fifo_late: a word into a full queue");
            assert (!(late_valid && waiting == '0))
                else $error("fifo_late: a late part without a word to belong to");
        end
    end
`endif
`endif

`ifdef FORMAL
    // Proved: what is offered is what was written, both parts of the same word, in order, and it holds still until it is
    // taken. The method is fifo_sync.sv's: one slot, any, stands for all. Taken for granted is what the two
    // assertions above ask of who writes.
    /* verilator lint_off PROCASSINIT */
    logic f_past_valid = 1'b0;
    /* verilator lint_on PROCASSINIT */
    logic [AW-1:0]    f_slot;
    logic [EARLY-1:0] f_early;      // what was written to the slot last
    logic [LATE-1:0]  f_late;
    logic [AW:0]      f_word;       // and which word that was, the first part and the second
    logic [AW:0]      f_word_late;

    always_ff @(posedge clk) begin
        f_past_valid <= 1'b1;
        f_slot       <= f_slot;
        if (early_valid && early_ptr[AW-1:0] == f_slot) begin
            f_early <= early_data;
            f_word  <= early_ptr;
        end
        if (late_valid && late_ptr[AW-1:0] == f_slot) begin
            f_late      <= late_data;
            f_word_late <= late_ptr;
        end
    end

    wire [AW:0]   f_whole  = late_ptr - rd_ptr;
    wire [AW-1:0] f_offset = f_slot - rd_ptr[AW-1:0];

    always_ff @(posedge clk) begin
        if (!f_past_valid) assume (rst);
        assume (!(early_valid && count == (AW + 1)'(DEPTH)));
        assume (!(late_valid && waiting == '0));

        if (f_past_valid) begin
            assert (count <= (AW + 1)'(DEPTH));
            assert (waiting <= count && f_whole <= count);
            if (out_valid) assert (f_whole != '0);
            if ({1'b0, f_offset} < count)   assert (early_mem[f_slot] == f_early && f_word == rd_ptr + {1'b0, f_offset});
            if ({1'b0, f_offset} < f_whole) assert (late_mem[f_slot] == f_late && f_word_late == rd_ptr + {1'b0, f_offset});
            if (out_valid && rd_ptr[AW-1:0] == f_slot)
                assert (out_early == f_early && out_late == f_late && f_word == f_word_late);
        end
        if (f_past_valid && !$past(rst)) begin
            assert (rd_ptr == $past(rd_ptr) + (AW + 1)'($past(pop)));
            assert (out_valid == ($past(late_ptr) != rd_ptr));
            if ($past(out_valid) && !$past(out_ready))
                assert (out_valid && $stable(out_early) && $stable(out_late));
        end

        cover (f_past_valid && count == (AW + 1)'(DEPTH) && waiting == (AW + 1)'(DEPTH));
        cover (f_past_valid && pop && early_valid && late_valid && waiting == (AW + 1)'(2));
    end
`endif
endmodule
