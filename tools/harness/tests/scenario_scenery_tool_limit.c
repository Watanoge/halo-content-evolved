#include "harness.h"

enum { _object_type_scenery = 6, NUMBER_OF_OBJECT_TYPES = 12 };
enum { first_hs_object_name_type = 0 };

struct tag_block {
    long count;
    void *address;
    void *definition;
};

struct tag_validation {
    int corrections;
};

struct scenario_object_name {
    char name[32];
    short runtime_object_type;
    short runtime_scenario_datum_index;
};

struct scenario {
    struct tag_block object_names;
    struct tag_block scenery;
};

struct hs_syntax_node {
    short type;
    short short_value;
    long data;
    long source_offset;
};

static struct scenario test_scenario;
static struct scenario *global_scenario_get(void) { return &test_scenario; }

static struct tag_block const *scenario_object_placements(struct scenario const *scenario, short object_type) {
    return object_type == _object_type_scenery ? &scenario->scenery : NULL;
}

static void tag_validate_correct(struct tag_validation *validation, char const *fmt, ...) {
    (void)fmt;
    validation->corrections++;
}

static struct hs_syntax_node test_expr;
static struct hs_syntax_node *hs_syntax_get(long idx) { (void)idx; return &test_expr; }

static struct {
    char const *compiled_source;
    char error_buffer[128];
    char const *error;
    long error_offset;
} hs_compile_globals;

static char const *hs_type_names[] = { "object_name" };
static unsigned long const hs_object_type_masks[] = { 1UL << _object_type_scenery };
#define HS_TYPE_IS_OBJECT_NAME(t) ((t) == 0)
#define TAG_BLOCK_GET_ELEMENT(block, idx, type) ((type *)(block)->address + (idx))
#define csstrcmp strcmp
#undef match_assert
#define match_assert(file, line, cond) CHECK((cond), "match_assert failed")

static short scenario_object_name_index_from_string(struct scenario *scn, char const *s) {
    struct scenario_object_name *names = (struct scenario_object_name *)scn->object_names.address;
    long i;
    for (i = 0; i < scn->object_names.count; i++) {
        if (!strcmp(names[i].name, s))
            return (short)i;
    }
    return NONE;
}

#include "under_test.inc"

int main(int argc, char **argv) {
    static struct scenario_object_name names[2];
    struct tag_validation val;
    val.corrections = 0;
    CHECK(argc == 2, "case required");

    memset(names, 0, sizeof(names));
    strcpy(names[0].name, "scenery_2007");
    names[0].runtime_object_type = _object_type_scenery;
    names[0].runtime_scenario_datum_index = 2007;

    strcpy(names[1].name, "dangling_ref");
    names[1].runtime_object_type = _object_type_scenery;
    names[1].runtime_scenario_datum_index = 2017;

    test_scenario.object_names.count = 2;
    test_scenario.object_names.address = names;
    test_scenario.scenery.count = 2017;
    test_scenario.scenery.address = names; /* non-NULL placeholder */

    CHECK(scenario_check_object_names(&val, &test_scenario), "check_object_names failed");
    CHECK(names[0].runtime_object_type == _object_type_scenery && names[0].runtime_scenario_datum_index == 2007,
        "valid >2000 scenery object_name must stay intact");
    CHECK(names[1].runtime_object_type == NONE && names[1].runtime_scenario_datum_index == NONE,
        "out-of-range placement must reset to NONE");
    CHECK(val.corrections == 1, "expected 1 correction for out-of-range placement");

    if (!strcmp(argv[1], "scenery-over-2000")) {
        hs_compile_globals.compiled_source = "scenery_2007";
        hs_compile_globals.error = NULL;
        test_expr.type = 0;
        test_expr.short_value = NONE;
        test_expr.source_offset = 0;
        CHECK(hs_parse_object_name(0), "scenery placement 2007 should parse");
        CHECK(test_expr.short_value == 0, "expected index 0");
        return 0;
    }
    if (!strcmp(argv[1], "dangling-object-name")) {
        hs_compile_globals.compiled_source = "dangling_ref";
        hs_compile_globals.error = NULL;
        test_expr.type = 0;
        test_expr.short_value = NONE;
        test_expr.source_offset = 0;
        CHECK(!hs_parse_object_name(0), "NONE object_name must fail gracefully without assert");
        CHECK(hs_compile_globals.error != NULL &&
            !strcmp(hs_compile_globals.error, "this is not a valid object name."),
            "unexpected error string");
        return 0;
    }
    CHECK(0, "unknown case");
    return 1;
}
