// The texture cache: keeps copies of blocks of the memory in block RAM, so
// that the rasteriser can read four texture words at once in every clock,
// and fetches a block from the memory when a pixel needs one that is not
// there.
//
// It knows nothing of textures. A block is 2**BLOCK words of the memory from
// an address that is a multiple of that (64 words: one row of the SDRAM
// holds eight of them side by side, so a block is read in one go). Textures
// are kept in the memory in such an order that a block is an 8 x 8 square
// of texels, and that the four texels around any point have four different
// lowest two address bits (sim/models/raster_model.py, "The texture").
//
// So the cache's storage is four memories, one for each value of an address's lowest
// two bits ("quarter" below), as in the texel storage this replaces: a
// lookup asks each of the four for one word, and each of those may be in a
// different block.
//
// Which blocks are there. A block can be in one set only: the one numbered by
// the lowest SETS bits of its number. A set has room for two blocks, its two
// "ways", so two blocks whose numbers end in the same bits can both be kept; a third
// pushes one of them out. What is kept with each way of a set is the rest of
// the number of the block that is in it (the "tag") and whether there is
// one at all. A lookup reads both ways' tags for each of its four words and
// compares, and reads both ways' words, of which it then takes one.
//
// Which of the two goes: the one not used last. A lookup's four words can be
// in four sets, so every quarter keeps notes of its own, a bit for each set:
// the way in which its own last word from that set was. Only a lookup with
// all it needs (lk_hit) counts as use. When a block is fetched, the notes of the
// first quarter that misses it say where it goes, the other way, and all four
// then note that way. An empty cache fills way 0 first.
// (sim/ref_model/pipeline.hpp, TexCache, is the same rule in C++; the bench holds
// every fetch to it.)
//
// A lookup takes three clocks, and one can start in every clock:
//
//   0   lk_valid, with for each quarter: whether a word of it is needed,
//       its block's number and its offset in the block. The tags and the
//       words are read at the same time (rtl/shade/rast_texram.sv)
//   1   the tags are there
//   2   compared, each quarter for itself: is its block in the cache, and in
//       which way?
//   3   lk_hit, if all that are needed are, with the four words, each from its way; or lk_miss.
//       (Both come out of a cell or two, not out of a register.)
//
// A miss: lk_miss is high for one clock, and `busy` from that clock on. The
// lookup that missed, those started after it and the one offered in that
// very clock are dropped, without a word about them. The first block that
// was missing is fetched: 2**BLOCK reads, as fast as the memory takes them,
// the first of them asked for in the clock after lk_miss.
// When `busy` is low again that block is in the cache, and the user starts
// again with the lookup that missed. If that needs another block as well it
// misses again, at most four times. (Its own blocks never push each other
// out: neighbouring squares of a texture have numbers that differ in their
// lowest two bits, which is why SETS must be at least 2.)
//
// No lookups while `busy`. So nothing is ever read while it is written, and
// a block that is half fetched is never seen.
//
// `flush`, one clock while not busy and with no lookup on its way, empties the cache: every set is
// marked as having no block, one per clock (`busy` meanwhile). The same
// happens after reset. Whoever writes to a part of the memory that may be
// in the cache has to do this, or the old words stay.
module rast_cache #(
    parameter int unsigned AW    = 24,
    parameter int unsigned BLOCK = 6,     // a block is 2**BLOCK words; at least 3
    parameter int unsigned SETS  = 8,     // 2**SETS sets of two blocks; at least 2

    localparam int unsigned BKW = AW - BLOCK,     // bits of a block's number
    localparam int unsigned WW  = BLOCK - 2       // bits of a word's offset in its quarter of a block
) (
    input  logic                clk,
    input  logic                rst,        // synchronous, active high

    input  logic                flush,      // one clock, not while busy, nor with a lookup on its way
    output logic                busy,
    output logic [31:0]         fetches,    // blocks fetched since the last flush
    output logic                fetched,    // one clock for each block that is fetched

    input  logic                lk_valid,   // not while busy
    input  logic [3:0]          lk_need,    // which quarters' words are needed
    input  logic [3:0][BKW-1:0] lk_block,   // for each quarter: the block's number,
    input  logic [3:0][WW-1:0]  lk_word,    //   and the word's offset in the block (without its lowest two bits)
    output logic                lk_hit,     // three clocks later: all that was needed is there,
    output logic [3:0][15:0]    lk_data,    //   and these are the words
    output logic                lk_miss,    // or it is not: see above

    output logic                req_valid,  // memory reads
    input  logic                req_ready,
    output logic [AW-1:0]       req_addr,
    input  logic                rsp_valid,
    input  logic [15:0]         rsp_rdata
);
    localparam int unsigned TAGW = BKW - SETS;
    localparam int unsigned DW   = SETS + WW;           // address bits of one of the four memories

    if (BLOCK < 3 || SETS < 2 || BKW <= SETS) begin : g_check
        $error("rast_cache: BLOCK must be at least 3, SETS at least 2, and the cache smaller than the memory");
    end

    // ---- what is written -------------------------------------------------------
    // Through registers: these come from one place and go to block RAMs all
    // over the chip.
    logic [1:0]      tag_we;        // for each way
    logic [SETS-1:0] tag_at;
    logic [TAGW:0]   tag_new;       // {there is a block, the rest of its number}
    logic [1:0]      word_we;
    logic [1:0]      word_quarter;
    logic [DW-1:0]   word_at;
    logic [15:0]     word_new;

    // ---- lookups -----------------------------------------------------------------
    logic                v1, v2, v3;
    logic [3:0]          need1, need2;
    logic [3:0][BKW-1:0] block1, block2;
    logic [TAGW:0]       tag_ram [4][2];    // for each quarter and way: from the tag memories, late in the clock
    logic [TAGW:0]       tag_q [4][2];      // and a clock later
    logic [3:0][1:0]     found;             // for each quarter: the way its block is in
    logic [3:0]          ok3;               // a clock later, with the words: it is in one, or is not needed,
    logic [3:0]          way3;              //   and it is in the second
    logic [15:0]         words [4][2];

    for (genvar b = 0; b < 4; b++) begin : g_quarter
        for (genvar w = 0; w < 2; w++) begin : g_way
            ram_dual_clock #(.WIDTH(TAGW + 1), .DEPTH(2**SETS)) u_tags (
                .wr_clk (clk),
                .wr_en  (tag_we[w]),
                .wr_addr(tag_at),
                .wr_data(tag_new),
                .rd_clk (clk),
                .rd_addr(lk_block[b][SETS-1:0]),
                .rd_data(tag_ram[b][w])
            );

            rast_texram #(.WORDS(2**DW), .AW(DW)) u_words (
                .clk    (clk),
                .wr_en  (word_we[w] && word_quarter == 2'(b)),
                .wr_addr(word_at),
                .wr_data(word_new),
                .rd_addr({lk_block[b][SETS-1:0], lk_word[b]}),
                .rd_data(words[b][w])
            );

            always_ff @(posedge clk) tag_q[b][w] <= tag_ram[b][w];

            assign found[b][w] = (tag_q[b][w] == {1'b1, block2[b][BKW-1:SETS]});
        end

        always_ff @(posedge clk) begin
            ok3[b]  <= !need2[b] || (found[b] != 2'b00);
            way3[b] <= found[b][1];
        end

        assign lk_data[b] = words[b][way3[b]];
    end

    // All four together only here, behind the registers. Decided in the clock before, the path went from eight tags through
    // the comparisons and this to everything that a miss stops, ten cells, and was the slowest of half the placements.
    // It is in time: the lookups behind the one that misses are stopped by lk_miss before they are answered.
    assign lk_hit  = v3 && (ok3 == '1);
    assign lk_miss = v3 && (ok3 != '1);

    // The first quarter whose block is missing.
    logic [3:0][BKW-1:0] block3;
    logic [BKW-1:0]      wanted;
    logic [1:0]          asker;
    always_comb begin
        wanted = block3[3];
        asker  = 2'd3;
        for (int b = 2; b >= 0; b--) begin
            if (!ok3[b]) begin
                wanted = block3[b];
                asker  = 2'(b);
            end
        end
    end

    always_ff @(posedge clk) begin
        v1      <= lk_valid && !lk_miss && !rst;
        v2      <= v1 && !lk_miss && !rst;
        v3      <= v2 && !lk_miss && !rst;
        need1   <= lk_need;
        need2   <= need1;
        block1  <= lk_block;
        block2  <= block1;
        block3  <= block2;
    end

    // ---- fetching and forgetting ---------------------------------------------------
    typedef enum logic [2:0] {C_FORGET, C_IDLE, C_FETCH, C_TAG, C_SETTLE} state_t;
    state_t state;

    logic [SETS-1:0]  forget_at;   // forgetting: the set that is next
    logic [BKW-1:0]   fetching;    // the block being fetched
    logic [1:0]       asking;      // the quarter that wants it
    logic [BLOCK:0]   to_ask;      // reads still to ask for
    logic [BLOCK-1:0] word;        // the offset in the block of the next answer

    logic             got;         // an answer, a clock ago (it comes late in the clock),
    logic [15:0]      got_data;    //   and what it was

    always_ff @(posedge clk) begin
        got      <= rsp_valid && !rst;
        got_data <= rsp_rdata;
    end

    assign busy = (state != C_IDLE) || lk_miss;

    // ---- which way ------------------------------------------------------------------
    // The notes are written through registers: by a hit two clocks after it was
    // found, and by a tag. The last hit before a miss was found a clock before the miss at the
    // latest, and `fetching` is there two clocks after the miss: by then the hit is noted. `way` is a clock
    // behind that, as is the first answer's place in `got` at the soonest, and nothing
    // is noted again until the tag is written.
    logic [3:0]           need3;
    logic [3:0]           used_last;            // each quarter's note of the set being filled
    logic                 way;                  // the way being filled

    for (genvar b = 0; b < 4; b++) begin : g_notes
        logic            last [2**SETS];
        logic            note, note_way;
        logic [SETS-1:0] note_at;

        always_ff @(posedge clk) begin
            need3[b] <= need2[b];
            if (tag_we != 2'b00) begin          // (never in the clock of a hit: the cache is busy)
                note     <= 1'b1;
                note_at  <= tag_at;
                note_way <= tag_we[1];
            end else begin
                note     <= lk_hit && need3[b];
                note_at  <= block3[b][SETS-1:0];
                note_way <= way3[b];
            end
            if (note) last[note_at] <= note_way;
        end

        assign used_last[b] = last[fetching[SETS-1:0]];
    end

    always_ff @(posedge clk) way <= !used_last[asking];

    // What the user promises (rtl/common/promise.sv; not in the hardware): no
    // lookup while busy, but for the one that is offered in the very clock
    // the miss is said, which is dropped; and `flush` only while not busy,
    // or it would be lost, and with no lookup on its way, which would get no answer. Since words and tags are written only while busy
    // (and a clock longer: C_SETTLE), nothing is read while it is written.
    promise no_lookup_while_busy (.clk, .rst, .kept(!(lk_valid && busy && !lk_miss)));
    promise flush_while_not_busy (.clk, .rst, .kept(!(flush && (busy || lk_valid || v1 || v2))));

    always_ff @(posedge clk) begin
        tag_we  <= 2'b00;
        word_we <= 2'b00;
        fetched <= 1'b0;
        unique case (state)
            C_FORGET: begin
                tag_we    <= 2'b11;             // noted as the second way: the first is filled first
                tag_at    <= forget_at;
                tag_new   <= '0;
                forget_at <= forget_at + SETS'(1);
                if (forget_at == '1) state <= C_SETTLE;
            end
            C_IDLE: begin
                if (flush) begin
                    forget_at <= '0;
                    fetches   <= '0;
                    state     <= C_FORGET;
                end else if (lk_miss) begin
                    fetching  <= wanted;
                    asking    <= asker;
                    req_valid <= 1'b1;
                    req_addr  <= {wanted, BLOCK'(0)};
                    to_ask    <= (BLOCK + 1)'(2**BLOCK);
                    word      <= '0;
                    fetches   <= fetches + 32'd1;
                    fetched   <= 1'b1;
                    state     <= C_FETCH;
                end
            end
            C_FETCH: begin
                if (req_valid && req_ready) begin
                    req_addr <= req_addr + AW'(1);
                    to_ask   <= to_ask - (BLOCK + 1)'(1);
                    if (to_ask == (BLOCK + 1)'(1)) req_valid <= 1'b0;
                end
                if (got) begin
                    word_we      <= {way, !way};
                    word_quarter <= word[1:0];
                    word_at      <= {fetching[SETS-1:0], word[BLOCK-1:2]};
                    word_new     <= got_data;
                    word         <= word + BLOCK'(1);
                    if (word == '1) state <= C_TAG;
                end
            end
            C_TAG: begin
                tag_we  <= {way, !way};
                tag_at  <= fetching[SETS-1:0];
                tag_new <= {1'b1, fetching[BKW-1:SETS]};
                state   <= C_SETTLE;
            end
            // The last tag is written in this clock. A lookup in it would
            // read the tag as it was, so `busy` lasts one clock more.
            C_SETTLE: state <= C_IDLE;
            default: state <= C_FORGET;
        endcase

        if (rst) begin
            state     <= C_FORGET;
            forget_at <= '0;
            fetches   <= '0;
            fetched   <= 1'b0;
            req_valid <= 1'b0;
        end
    end

`ifdef FORMAL
    // What is proved, for all time, whatever is asked and however fast or slow the memory is
    // (an answer can be there in the clock after its request):
    //
    //   1. The way that is filled is not the one that the quarter that misses used last. What it used
    //      last is kept here at once, with a hit or a tag, and not through registers as above: so
    //      a note is always there in time.
    //   2. Every lookup is answered three clocks later, by a hit or a miss, unless it is dropped.
    //   3. A fetch asks for all the words of its block and for no more, and is over when all have come.
    //
    // Not here: that the words of a hit are the memory's. sim/cocotb/test_rast_cache.py looks at that.
    /* verilator lint_off PROCASSINIT */
    logic f_past_valid = 1'b0;
    /* verilator lint_on PROCASSINIT */
    always_ff @(posedge clk) f_past_valid <= 1'b1;
    always_comb if (!f_past_valid) assume (rst);

    // The memory: as many answers as were asked for.
    logic [BLOCK:0] f_open;                         // asked for and not answered
    always_ff @(posedge clk) begin
        if (rst) f_open <= '0;
        else     f_open <= f_open + (BLOCK + 1)'(req_valid && req_ready) - (BLOCK + 1)'(rsp_valid);
    end
    always_comb if (f_open == '0) assume (!rsp_valid);

    logic f_v3;
    logic f_second;                                 // not the first clock of a fetch
    always_ff @(posedge clk) begin
        f_v3     <= v2 && !lk_miss && !rst;
        f_second <= state == C_FETCH;
        if (f_past_valid && !rst) begin
            assert ((lk_hit || lk_miss) == f_v3 && !(lk_hit && lk_miss));                                   // 2
            // A miss is said while the cache is idle, and nothing is under way while it is busy.
            if (lk_miss) assert (state == C_IDLE);
            if (state != C_IDLE) assert (!v1 && !v2 && !lk_hit && !lk_miss);
            if (state == C_IDLE || state == C_FETCH) assert (tag_we == 2'b00);
            // 3: what is still to ask for, what is open, what is in `got` and what is written make a block.
            if (state == C_FETCH) begin
                assert (32'(to_ask) + 32'(f_open) + 32'(got) + 32'(word) == 2**BLOCK);
                assert (req_valid == (to_ask != '0));
                assert (req_addr[AW-1:BLOCK] == fetching || to_ask == '0);
                assert (to_ask == '0 || 32'(req_addr[BLOCK-1:0]) + 32'(to_ask) == 2**BLOCK);
                if (!f_second) assert (!got);
            end else begin
                assert (f_open == '0 && !got && !req_valid);
            end
        end
    end

    // 1, for each quarter and any set (f_set keeps what it starts with, so what holds for it holds for all).
    logic [SETS-1:0] f_set;
    always_ff @(posedge clk) f_set <= f_set;

    for (genvar b = 0; b < 4; b++) begin : g_f_notes
        logic f_used, f_known;                      // the way of f_set used last, and whether any was
        always_ff @(posedge clk) begin
            if (rst) f_known <= 1'b0;
            else if (tag_we != 2'b00 && tag_at == f_set) begin
                f_used  <= tag_we[1];
                f_known <= 1'b1;
            end else if (lk_hit && need3[b] && block3[b][SETS-1:0] == f_set) begin
                f_used  <= way3[b];
                f_known <= 1'b1;
            end
        end

        always_ff @(posedge clk) begin
            if (f_past_valid && !rst && f_known) begin
                assert (f_used == ((g_notes[b].note && g_notes[b].note_at == f_set) ? g_notes[b].note_way : g_notes[b].last[f_set]));
                if (state == C_FETCH) assert (!g_notes[b].note);
                if (fetching[SETS-1:0] == f_set && asking == 2'(b)) begin
                    if (state == C_FETCH && f_second) assert (way == !f_used);
                    if (state == C_FETCH && got)      assert (way == !f_used);                              // 1: a word's way
                    if (state == C_TAG)               assert (way == !f_used);                              // 1: the tag's
                end
            end
        end
    end

    // Reachable: an answer as early as it can be.
    always_ff @(posedge clk) begin
        if (f_past_valid && !rst) begin
            cover (state == C_FETCH && got && word == '0 && $past(!f_second, 2));
        end
    end
`endif
endmodule
