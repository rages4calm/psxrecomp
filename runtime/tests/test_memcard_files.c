/* What a start does with a card file it cannot use: never write over it, leave
 * the slot empty and say why. Includes memcard.c, so that opening a file can
 * be made to fail as it does while another program holds it. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int refused_opens;
static FILE *test_fopen(const char *path, const char *mode) {
    if (mode[0] == 'r' && refused_opens > 0) { --refused_opens; errno = EACCES; return NULL; }
    return fopen(path, mode);
}
#define fopen test_fopen
#include "../src/memcard.c"
#undef fopen

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
#define CARD1 "cards/card1.mcd"

static uint8_t image[MEMCARD_SIZE + 1], before[MEMCARD_SIZE + 1];

static size_t read_file(const char *path, uint8_t *out) {
    FILE *f = fopen(path, "rb");
    if (!f) return (size_t)-1;
    const size_t n = fread(out, 1, MEMCARD_SIZE + 1, f);
    fclose(f);
    return n;
}

static void write_file(const char *path, const void *data, size_t size) {
    FILE *f = fopen(path, "wb");
    CHECK(f && fwrite(data, 1, size, f) == size && fclose(f) == 0);
}

static void test_a_card_with_a_save_survives(void) {
    const uint8_t name[20] = "BASCUS-TEST";
    uint8_t save[MEMCARD_BLOCK_BYTES];
    memset(save, 7, sizeof save);

    /* No file yet: a new card is made. */
    memcard_init("cards");
    CHECK(memcard_is_present(0) && memcard_slot_problem(0) == MEMCARD_PROBLEM_NONE);
    CHECK(read_file(CARD1, before) == MEMCARD_SIZE && before[0] == 'M' && before[1] == 'C');
    CHECK(memcard_store_block_file(0, name, save) == 0);
    CHECK(read_file(CARD1, before) == MEMCARD_SIZE && before[MEMCARD_SECTOR_SIZE] == 0x51);

    /* Held for a moment: opened a little later. */
    refused_opens = 1;
    memcard_init("cards");
    CHECK(memcard_is_present(0) && memcard_slot_problem(0) == MEMCARD_PROBLEM_NONE);
    CHECK(read_file(CARD1, image) == MEMCARD_SIZE && !memcmp(image, before, MEMCARD_SIZE));

    /* Held all the time: the slot is empty, the file is as it was. */
    refused_opens = 1000000;
    memcard_init("cards");
    refused_opens = 0;
    CHECK(!memcard_is_present(0) && memcard_slot_problem(0) == MEMCARD_PROBLEM_UNREADABLE);
    memcard_flush_all();
    static uint8_t other[MEMCARD_SIZE];
    CHECK(memcard_import_raw(0, other) == -1);
    CHECK(read_file(CARD1, image) == MEMCARD_SIZE && !memcmp(image, before, MEMCARD_SIZE));

    /* A match binds a file of its own to the slot; afterwards the player's is
     * still not to be written while it does not open. */
    CHECK(memcard_rebind_path(0, "cards/match.mcd") == 0 && memcard_import_raw(0, other) == 0);
    CHECK(memcard_rebind_path(0, CARD1) == 0);
    refused_opens = 1000000;
    memcard_reload_bound();
    refused_opens = 0;
    CHECK(!memcard_is_present(0) && memcard_slot_problem(0) == MEMCARD_PROBLEM_UNREADABLE);
    CHECK(memcard_import_raw(0, other) == -1);
    CHECK(read_file(CARD1, image) == MEMCARD_SIZE && !memcmp(image, before, MEMCARD_SIZE));
    memcard_reload_bound();
    CHECK(memcard_is_present(0) && memcard_slot_problem(0) == MEMCARD_PROBLEM_NONE);
}

static void test_a_short_file_is_named_and_kept(void) {
    static const size_t sizes[] = {0, 4096, MEMCARD_SIZE - 1};
    for (size_t i = 0; i < sizeof sizes / sizeof *sizes; ++i) {
        write_file(CARD1, before, sizes[i]);
        memcard_init("cards");
        CHECK(!memcard_is_present(0) && memcard_slot_problem(0) == MEMCARD_PROBLEM_SIZE);
        CHECK(memcard_is_present(1) && memcard_slot_problem(1) == MEMCARD_PROBLEM_NONE);
        CHECK(read_file(CARD1, image) == sizes[i] && !memcmp(image, before, sizes[i]));
    }
}

static void test_a_card_that_cannot_be_made(void) {
    const MemcardSlotConfig first_only[2] = {{NULL, 1}, {NULL, 0}};
    write_file("a-file", "x", 1);
    memcard_init_slots("a-file/saves", first_only);
    CHECK(!memcard_is_present(0) && memcard_slot_problem(0) == MEMCARD_PROBLEM_NOT_CREATED);
    CHECK(memcard_slot_problem(1) == MEMCARD_PROBLEM_NONE);   /* switched off is no fault */
}

/* Two slots never share a file because the folder's name was cut. The folders
 * need not be creatable here: only the names are looked at. */
static void test_long_folder_names(void) {
    static char dir[MEMCARD_PATH_MAX + 1];
    static const size_t lengths[] = {400, 501, 505, 506, 511, 1000, MEMCARD_PATH_MAX - 1};
    for (size_t i = 0; i < sizeof lengths / sizeof *lengths; ++i) {
        const char *one = NULL, *two = NULL;
        memset(dir, 'x', lengths[i]);
        dir[lengths[i]] = '\0';
        memcard_init(dir);
        memcard_debug_info(0, &one, NULL, NULL, NULL);
        memcard_debug_info(1, &two, NULL, NULL, NULL);
        if (lengths[i] + sizeof "/card1.mcd" > MEMCARD_PATH_MAX) {
            CHECK(!one[0] && !two[0] && !memcard_is_present(0) && !memcard_is_present(1));
            CHECK(memcard_slot_problem(0) == MEMCARD_PROBLEM_PATH_TOO_LONG);
            CHECK(memcard_slot_problem(1) == MEMCARD_PROBLEM_PATH_TOO_LONG);
            continue;
        }
        CHECK(strlen(one) == lengths[i] + strlen("/card1.mcd"));
        CHECK(!strcmp(one + lengths[i], "/card1.mcd") && !strcmp(two + lengths[i], "/card2.mcd"));
    }

    /* A card in use whose new name does not fit has no file any more. */
    memset(dir, 'x', MEMCARD_PATH_MAX);
    dir[MEMCARD_PATH_MAX] = '\0';
    write_file(CARD1, before, MEMCARD_SIZE);
    memcard_init("cards");
    CHECK(memcard_rebind_path(0, dir) == -1 && !memcard_is_present(0));
    memcard_init("cards");
    CHECK(memcard_rebind_dir(dir) == -1);
    memcard_flush_all();
    CHECK(read_file(CARD1, image) == MEMCARD_SIZE && !memcmp(image, before, MEMCARD_SIZE));
}

static int told;
static char told_path[MEMCARD_PATH_MAX], told_reason[256];
static void write_failed_told(int card, const char *path, const char *reason) {
    CHECK(card == 0);
    ++told;
    snprintf(told_path, sizeof told_path, "%s", path);
    snprintf(told_reason, sizeof told_reason, "%s", reason);
}

/* A card that stops being writable is reported once, with the file's name and
 * the system's reason, and again only after a write that worked. */
static void test_a_failed_write_is_told(void) {
    static uint8_t sector[MEMCARD_SECTOR_SIZE];
    write_file(CARD1, before, MEMCARD_SIZE);
    memcard_init("cards");
    memcard_set_write_failed(write_failed_told);
    CHECK(memcard_write_sector(0, 64, sector) == 0);
    memcard_flush(0);
    CHECK(told == 0 && memcard_last_flush_result(0) == 0);
    for (int round = 1; round <= 2; ++round) {
        CHECK(memcard_rebind_paths("a-file/saves/card1.mcd", NULL) == 0);
        for (int i = 0; i < 3; ++i) {
            CHECK(memcard_write_sector(0, 64, sector) == 0);
            memcard_flush(0);
            CHECK(memcard_last_flush_result(0) == -1);
        }
        CHECK(told == round && !strcmp(told_path, "a-file/saves/card1.mcd"));
        CHECK(told_reason[0] && strcmp(told_reason, "unknown reason") && strcmp(told_reason, "out of memory"));
        CHECK(memcard_rebind_paths(CARD1, NULL) == 0);
        memcard_flush(0);
        CHECK(told == round && memcard_last_flush_result(0) == 0);
    }
    printf("a failed write says: %s\n", told_reason);
    memcard_set_write_failed(NULL);
}

int main(void) {
    remove(CARD1);
    remove("cards/card2.mcd");
    test_a_card_with_a_save_survives();
    test_a_short_file_is_named_and_kept();
    test_a_card_that_cannot_be_made();
    test_long_folder_names();
    test_a_failed_write_is_told();
    printf("memory card files: PASS\n");
    return 0;
}
