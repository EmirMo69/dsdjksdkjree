#pragma once
// Why an OGXM v2 file was rejected. One value per rule family of
// docs/documentation/OGXM_FORMAT_SPEC.md, so a conformance test (13.3) can name the rule a
// file broke rather than only that it failed.

namespace ogxm {
namespace v2 {

enum class Error {
    OK = 0,
    TRUNCATED,          // a read past the end of a section, record or file
    MAGIC,              // 2.1
    VERSION,            // 2.1: min_reader above this reader
    FILE_SIZE,          // 2.1, 11: file_size, MAX_FILE_SIZE
    END_MARKER,         // 2.3
    SECTION_HEADER,     // 2.2: flag bits 1-7, MAX_SECTION_SIZE
    SECTION_ORDER,      // 2.4: order, duplicates, adjacency
    SECTION_CRITICAL,   // 2.2: an unknown CRITICAL section or a wrong CRITICAL bit
    SHAPE,              // 2.5
    LIMIT,              // 10
    VARINT,             // V1
    FRAMING,            // I1, 3.2: a record that does not end where it says
    STRING,             // 3.4, MAX_STRING
    VALUE,              // a field outside its kind's range (3.3, 5.1, D2)
    DEFAULT,            // 3.2: a default or an empty list written
    ACTION,             // 9.14: reserved, escape
    EXTRAS,             // 5.1: an extras field on the wrong action, or missing
    MARKER_SEAT,        // M2
    TURN,               // M2
    CUBE,               // M6
    RESIGN,             // 5.4.5
    GAME,               // 5, M7: winner and points_won
    SCORE,              // M8, 11
    RESULT,             // 4, 9.3
    CONTEXT,            // 4, 4.1: the match context's own rules
    DERIVED,            // R1
    LEVEL,              // 6.4 L1, L2
    ALTERNATIVES,       // 7.3 A1-A5
    PLACEMENT,          // 7: kind on the wrong ply, order, duplicates
    PLY_REF,            // 7, 6.5: bound, coverage
    VERDICT,            // 7.4
    PRODUCER_REF,       // 7.1 bit 8
    ANALYSIS_ID,        // 6
    MATCH_DIGEST,       // 6.1, 11
    SIGNATURE,          // 8.1, 8.6
    ANNOTATION,         // 8.4.1, 8.4.2
    DRAWING,            // 8.4.3 D1, D3
    CHECKSUM,           // 8.5
    CLOCK,              // 8.2, writer refusals
    VIDEO,              // 8.3, writer refusals
    JSON,               // Appendix A: a document the JSON projection cannot read
    MET,                // 6.6: a stored match equity table that does not fit its match
};

const char* error_name(Error e);

}  // namespace v2
}  // namespace ogxm
