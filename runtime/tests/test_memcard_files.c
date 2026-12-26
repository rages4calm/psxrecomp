/* What a start does with a card file it cannot use: never write over it, leave
 * the slot empty and say why. Includes memcard.c, so that opening a file can
 * be made to fail as it does while another program holds it. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int refused_opens, stores;
static FILE *test_fopen(const char *path, const char *mode) {
    if (mode[0] == 'r' && refused_opens > 0) { --refused_opens; errno = EACCES; return NULL; }
    return fopen(path, mode);
}
#include <recomp_persistence/atomic_file.h>
static int test_store(const char *path, const void *data, size_t size) {
    ++stores;
    return recomp_atomic_file_store(path, data, size);
}
#define fopen test_fopen
#define recomp_atomic_file_store test_store
#include "../src/memcard.c"
#undef recomp_atomic_file_store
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
    static const size_t sizes[] = {1, 4096, MEMCARD_SIZE - 1};
    for (size_t i = 0; i < sizeof sizes / sizeof *sizes; ++i) {
        write_file(CARD1, before, sizes[i]);
        memcard_init("cards");
        CHECK(!memcard_is_present(0) && memcard_slot_problem(0) == MEMCARD_PROBLEM_SIZE);
        CHECK(memcard_is_present(1) && memcard_slot_problem(1) == MEMCARD_PROBLEM_NONE);
        CHECK(read_file(CARD1, image) == sizes[i] && !memcmp(image, before, sizes[i]));
    }
}

/* An empty file, left by a first write that was cut off, holds no saves. */
static void test_an_empty_file_becomes_a_card(void) {
    write_file(CARD1, before, 0);
    memcard_init("cards");
    CHECK(memcard_is_present(0) && memcard_slot_problem(0) == MEMCARD_PROBLEM_NONE);
    CHECK(read_file(CARD1, image) == MEMCARD_SIZE && image[0] == 'M' && image[1] == 'C');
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

static uint8_t fill;
static void guest_writes(int sector, int expected) {
    uint8_t data[MEMCARD_SECTOR_SIZE];
    memset(data, ++fill, sizeof data);
    CHECK(memcard_write_sector(0, sector, data) == 0);
    CHECK(memcard_publish_sector(0) == expected);
}
static int on_file(int sector) {
    CHECK(read_file(CARD1, image) == MEMCARD_SIZE);
    return !memcmp(image + sector * MEMCARD_SECTOR_SIZE, cards[0].data + sector * MEMCARD_SECTOR_SIZE,
                   MEMCARD_SECTOR_SIZE);
}

/* A save of many sectors replaces the file twice, not once per sector. */
static void test_a_save_is_written_once(void) {
    uint64_t now = 1000;
    write_file(CARD1, before, MEMCARD_SIZE);
    memcard_init("cards");

    /* A host without a clock: every sector. */
    stores = 0;
    for (int i = 0; i < 3; ++i) guest_writes(64 + i, 0);
    CHECK(stores == 3 && on_file(66));

    memcard_tick(now);
    stores = 0;
    for (int i = 0; i < 65; ++i) {
        guest_writes(64 + i, 0);
        CHECK(stores == 1);
        memcard_tick(now += 33);
    }
    CHECK(on_file(64) && !on_file(65) && !on_file(128));
    memcard_tick(now += MEMCARD_QUIET_MS - 34);
    CHECK(stores == 1);
    memcard_tick(now += 34);
    CHECK(stores == 2 && on_file(65) && on_file(128));
    for (int i = 0; i < 100; ++i) memcard_tick(now += 100);
    CHECK(stores == 2);

    /* A long one reaches the file on the way. */
    stores = 0;
    for (uint64_t end = now + 2 * MEMCARD_WAIT_MAX_MS + 100; now < end; memcard_tick(now += 33)) guest_writes(200, 0);
    CHECK(stores == 3);

    /* Whatever uses or changes the files gets the save first. */
    guest_writes(201, 0);
    CHECK(!on_file(201));
    memcard_settle();
    CHECK(on_file(201));
    guest_writes(202, 0); guest_writes(203, 0);
    CHECK(!on_file(203) && memcard_rebind_path(0, "cards/match.mcd") == 0 && on_file(203));
    CHECK(memcard_rebind_path(0, CARD1) == 0);
    guest_writes(204, 0); guest_writes(205, 0);
    CHECK(!on_file(205) && memcard_reload_bound() == 0 && on_file(205));
    guest_writes(206, 0); guest_writes(207, 0);
    CHECK(!on_file(207));
    memcard_flush_all();
    CHECK(on_file(207));
    guest_writes(208, 0); guest_writes(209, 0);
    CHECK(!on_file(209));
    memcard_init("cards");
    CHECK(on_file(209));

    /* The guest hears of a file that cannot be written: at once when it is so
     * from the start, else with the next sector after the attempt. */
    told = 0;
    memcard_set_write_failed(write_failed_told);
    CHECK(memcard_rebind_paths("a-file/saves/card1.mcd", NULL) == 0);
    guest_writes(210, -1); guest_writes(211, -1);
    CHECK(told == 1);
    CHECK(memcard_rebind_paths(CARD1, NULL) == 0);
    guest_writes(212, 0); guest_writes(213, 0);
    CHECK(on_file(210) && !on_file(213));
    strcpy(cards[0].filepath, "a-file/saves/card1.mcd");   /* the disk goes away */
    memcard_tick(now += 1); memcard_tick(now += MEMCARD_QUIET_MS);
    CHECK(told == 2);
    guest_writes(214, -1);
    CHECK(memcard_rebind_paths(CARD1, NULL) == 0);
    memcard_flush_all();
    CHECK(on_file(213) && on_file(214));
    memcard_set_write_failed(NULL);
}

int main(void) {
    remove(CARD1);
    remove("cards/card2.mcd");
    test_a_card_with_a_save_survives();
    test_a_short_file_is_named_and_kept();
    test_an_empty_file_becomes_a_card();
    test_a_card_that_cannot_be_made();
    test_long_folder_names();
    test_a_failed_write_is_told();
    test_a_save_is_written_once();
    printf("memory card files: PASS\n");
    return 0;
}
