/* The real writer and loader accept a state from another build only when
 * everything the two builds must share matches. */
#define main boot_state_handoff_tests
#include "test_boot_state_handoff.c"
#undef main

#define TEST_BIOS  123u
#define TEST_ENTRY 0x801b0000u

static uint8_t *image, *work;
static size_t image_len;

static uint8_t *part_of(uint8_t *p, uint32_t tag)
{
    size_t offset, framed;
    uint8_t *payload = test_find_section(p, image_len, tag, &offset, &framed);
    assert(payload && test_u32(p + offset + 4) == 0); /* stored uncompressed */
    return payload;
}

/* A fresh copy of the saved state, as a different build would have written it:
 * other compiler hash, ABI and codegen versions, and execution identity. */
static void from_another_build(void)
{
    uint8_t *record;
    memcpy(work, image, image_len);
    record = part_of(work, BS_SEC_BUILD);
    u32(work + 16, 0x11111111u);
    u32(work + 20, test_u32(work + 20) + 1u);
    u32(record + 20, test_u32(work + 20));
    u32(record + 16, 3u);
    u32(work + 24, 3u ^ (uint32_t)PSX_SAVESTATE_IMPL_TAG);
    u32(work + 32, test_u32(work + 32) ^ test_u32(record + 24) ^ 0x22222222u);
    u32(record + 24, 0x22222222u);
}

static int accepted(uint32_t bios, uint32_t entry)
{
    char reason[256];
    assert(!boot_state_check_buffer(work, image_len, bios, entry, reason, sizeof reason));
    return boot_state_check_buffer_any_build(work, image_len, bios, entry, reason, sizeof reason);
}

/* Refused for exactly this reason, with nothing in the machine changed. */
static void refused(uint32_t bios, uint32_t entry, const char *want)
{
    CPUState cpu = {0};
    char reason[256];
    const int restores = device_restores;
    assert(!boot_state_check_buffer_any_build(work, image_len, bios, entry, reason, sizeof reason));
    if (!strstr(reason, want)) printf("refused because '%s', expected '%s'\n", reason, want);
    assert(strstr(reason, want));
    cpu.pc = 0xdeadbeefu;
    ram[0x100] = 0x55;
    assert(!boot_state_load_buffer_impl(work, image_len, bios, entry, &cpu, NULL, 1, 1));
    assert(cpu.pc == 0xdeadbeefu && ram[0x100] == 0x55 && device_restores == restores);
    assert(!boot_state_load_unfinished());
}

static void save(CPUState *cpu)
{
    free(image);
    free(work);
    image = NULL;
    assert(boot_state_save_buffer(cpu, TEST_BIOS, TEST_ENTRY, &image, &image_len));
    work = malloc(image_len);
    assert(work);
}

/* A player's own file names the memory cards it was made with. */
static void cards_of_the_state(const CPUState *made, const char *path)
{
    static const uint64_t cards[2] = {0x1122334455667788ull, 0u};
    uint64_t seen[2];
    CPUState cpu = {0};
    FILE *f;
    size_t offset, framed;

    assert(boot_state_save_with_cards(made, TEST_BIOS, TEST_ENTRY, path, cards));
    assert(boot_state_load_any_build(path, TEST_BIOS, TEST_ENTRY, &cpu, NULL));
    assert(boot_state_loaded_cards(seen) && seen[0] == cards[0] && seen[1] == cards[1]);

    free(work);
    f = fopen(path, "rb");
    assert(f);
    work = malloc(image_len = 32u << 20);
    assert(work);
    image_len = fread(work, 1, image_len, f);
    fclose(f);
    remove(path);
    assert(test_find_section(work, image_len, BS_SEC_CARDS, &offset, &framed));
    /* A build that does not know the part loads the state as before. */
    u32(work + offset, 0x7f000001u);
    assert(boot_state_load_buffer(work, image_len, TEST_BIOS, TEST_ENTRY, &cpu));
    assert(!boot_state_loaded_cards(seen));
    /* A part of the wrong size is a damaged file. */
    u32(work + offset, BS_SEC_CARDS);
    u32(work + offset + 8, 15u);
    assert(!boot_state_load_buffer(work, image_len, TEST_BIOS, TEST_ENTRY, &cpu));

    /* Every other save stays without it. */
    save((CPUState *)made);
    assert(!test_find_section(image, image_len, BS_SEC_CARDS, &offset, &framed));
}

/* The title's data version travels with every state, rewind steps included. */
static void data_version_of_the_state(CPUState *cpu)
{
    uint8_t *raw = NULL;
    size_t raw_len, offset, framed;

    /* A title that sets none has the states it always had. */
    save(cpu);
    assert(!test_find_section(image, image_len, BS_SEC_DATA_VERSION, &offset, &framed));

    psx_mod_set_memory_data_version(3);
    save(cpu);
    assert(boot_state_save_buffer_raw(cpu, TEST_BIOS, TEST_ENTRY, &raw, &raw_len));
    psx_mod_set_memory_data_version(4);
    assert(boot_state_load_buffer(image, image_len, TEST_BIOS, TEST_ENTRY, cpu));
    assert(psx_mod_memory_data_version() == 3);
    psx_mod_set_memory_data_version(4);
    assert(boot_state_load_buffer(raw, raw_len, TEST_BIOS, TEST_ENTRY, cpu));
    assert(psx_mod_memory_data_version() == 3);
    free(raw);

    /* A state from before the title had one; a refused state changes nothing. */
    psx_mod_set_memory_data_version(4);
    assert(!boot_state_load_buffer(image, image_len, TEST_BIOS + 1u, TEST_ENTRY, cpu));
    assert(psx_mod_memory_data_version() == 4);
    memcpy(work, image, image_len);
    assert(test_find_section(work, image_len, BS_SEC_SPU, &offset, &framed));
    u32(work + offset + 8, 3u);              /* a damaged one */
    assert(!boot_state_load_buffer(work, image_len, TEST_BIOS, TEST_ENTRY, cpu));
    assert(psx_mod_memory_data_version() == 4);
    memcpy(work, image, image_len);
    assert(test_find_section(work, image_len, BS_SEC_DATA_VERSION, &offset, &framed));
    u32(work + offset, 0x7f000001u);
    assert(boot_state_load_buffer(work, image_len, TEST_BIOS, TEST_ENTRY, cpu));
    assert(psx_mod_memory_data_version() == 0);
}

static void other_game(CPUState *cpu, const char *want)
{
    char reason[256], id[BOOT_STATE_GAME_ID_CAP];
    const int restores = device_restores;
    assert(boot_state_other_game(image, 128, id, sizeof id) && !strcmp(id, "SLUS-00001"));
    assert(!boot_state_check_buffer(image, image_len, TEST_BIOS, TEST_ENTRY, reason, sizeof reason));
    assert(!strcmp(reason, want));
    assert(!boot_state_check_buffer(image, 256, TEST_BIOS, TEST_ENTRY, reason, sizeof reason));
    assert(!strcmp(reason, want));       /* the header check of a file sees it too */
    from_another_build();
    refused(TEST_BIOS, TEST_ENTRY, want);
    assert(!boot_state_load_buffer(image, image_len, TEST_BIOS, TEST_ENTRY, cpu));
    assert(device_restores == restores);
}

/* Two games with one entry PC keep their states apart. */
static void game_of_the_state(CPUState *cpu)
{
    static const char *const same[] = {"SLUS-00001", "slus_000.01", "SLUS00001", "", NULL};
    uint8_t *raw = NULL;
    size_t raw_len, offset, framed;
    char id[BOOT_STATE_GAME_ID_CAP], text[200];

    /* An unnamed state, as every older one is, loads in any game. */
    save(cpu);
    assert(!test_find_section(image, image_len, BS_SEC_GAME, &offset, &framed));
    boot_state_set_game("SLUS-00001");
    assert(!boot_state_other_game(image, image_len, id, sizeof id) && !id[0]);
    assert(boot_state_load_buffer(image, image_len, TEST_BIOS, TEST_ENTRY, cpu));

    /* Files name the game; rewind steps do not. */
    assert(boot_state_save_buffer_raw(cpu, TEST_BIOS, TEST_ENTRY, &raw, &raw_len));
    assert(!test_find_section(raw, raw_len, BS_SEC_GAME, &offset, &framed));
    free(raw);
    save(cpu);
    assert(test_find_section(image, image_len, BS_SEC_GAME, &offset, &framed));
    assert(offset == BOOT_STATE_HEADER_WIRE_BYTES);
    for (unsigned i = 0; i < sizeof same / sizeof *same; i++) {
        boot_state_set_game(same[i]);
        assert(!boot_state_other_game(image, image_len, id, sizeof id));
        assert(boot_state_load_buffer(image, image_len, TEST_BIOS, TEST_ENTRY, cpu));
        from_another_build();
        assert(accepted(TEST_BIOS, TEST_ENTRY));
    }
    boot_state_set_game("SLPS-00002");
    other_game(cpu, "game=SLUS-00001(want SLPS-00002)");
    boot_state_set_game("SLUS-000012");
    other_game(cpu, "game=SLUS-00001(want SLUS-000012)");

    /* A build that does not know the part loads the state as before. */
    memcpy(work, image, image_len);
    u32(work + offset, 0x7f000001u);
    assert(boot_state_load_buffer(work, image_len, TEST_BIOS, TEST_ENTRY, cpu));
    /* Text that is no id is a damaged file. */
    memcpy(work, image, image_len);
    work[offset + 16] = 1;
    assert(!boot_state_load_buffer(work, image_len, TEST_BIOS, TEST_ENTRY, cpu));
    assert(!boot_state_other_game(image, offset + 16 + 3, id, sizeof id));   /* cut short */
    assert(!boot_state_other_game(NULL, 0, NULL, 0));

    /* A very long id is cut the same way each time. */
    memset(text, 'A', sizeof text);
    text[sizeof text - 1] = '\0';
    boot_state_set_game(text);
    save(cpu);
    assert(boot_state_load_buffer(image, image_len, TEST_BIOS, TEST_ENTRY, cpu));
    boot_state_set_game(NULL);
}

int main(void)
{
    CPUState cpu = {0};
    uint8_t *raw = NULL;
    size_t raw_len, offset, framed;
    char reason[256];

    /* Sets the test machine up; its exact-build rules stay in place. */
    assert(!boot_state_handoff_tests());

    cpu.pc = 0x80050044u;
    ram[0x100] = 0xab;
    save(&cpu);

    /* Rewind and rollback snapshots carry no record. */
    assert(boot_state_save_buffer_raw(&cpu, TEST_BIOS, TEST_ENTRY, &raw, &raw_len));
    assert(!test_find_section(raw, raw_len, BS_SEC_BUILD, &offset, &framed));
    free(raw);

    /* This build's own state passes both checks. */
    assert(boot_state_check_buffer(image, image_len, TEST_BIOS, TEST_ENTRY, reason, sizeof reason));
    assert(boot_state_check_buffer_any_build(image, image_len, TEST_BIOS, TEST_ENTRY,
                                             reason, sizeof reason) && !reason[0]);

    /* The verdict does not depend on whether the caller wants the text. */
    memcpy(work, image, image_len);
    u32(work + 16, test_u32(work + 16) ^ 1u);
    assert(!boot_state_check_buffer(work, image_len, TEST_BIOS, TEST_ENTRY, reason, sizeof reason));
    assert(!boot_state_check_buffer(work, image_len, TEST_BIOS, TEST_ENTRY, NULL, 0));
    assert(!boot_state_check_buffer(work, image_len, TEST_BIOS, TEST_ENTRY, reason, 1));

    /* Another build's: refused by netplay, rewind and replays, loaded for a player. */
    from_another_build();
    assert(accepted(TEST_BIOS, TEST_ENTRY));
    assert(!boot_state_load_buffer(work, image_len, TEST_BIOS, TEST_ENTRY, &cpu));
    assert(!boot_state_load_buffer_checked(work, image_len, TEST_BIOS, TEST_ENTRY, &cpu, NULL));
    cpu.pc = 0;
    ram[0x100] = 0;
    assert(boot_state_load_buffer_impl(work, image_len, TEST_BIOS, TEST_ENTRY, &cpu, NULL, 1, 1));
    assert(cpu.pc == 0x80050044u && ram[0x100] == 0xab);

    /* What the two builds must share. */
    refused(TEST_BIOS + 1u, TEST_ENTRY, "bios=");
    refused(TEST_BIOS, TEST_ENTRY + 4u, "entry=");
    {
        static const struct { unsigned word; const char *reason; } fields[] = {
            {0, "build_record="}, {1, "format_revision="}, {2, "enhanced_profile="},
            {3, "implementation_tag="}, {4, "record_codegen_ver="},
            {5, "record_abi_tag="}, {6, "record_execution="},
        };
        for (unsigned i = 0; i < sizeof fields / sizeof *fields; i++) {
            from_another_build();
            uint8_t *word = part_of(work, BS_SEC_BUILD) + 4u * fields[i].word;
            u32(word, test_u32(word) ^ 1u);
            refused(TEST_BIOS, TEST_ENTRY, fields[i].reason);
        }
    }
    from_another_build();
    u32(work + 20, test_u32(work + 20) ^ 0x20000u); /* the PGXP flavor bit */
    u32(part_of(work, BS_SEC_BUILD) + 20, test_u32(work + 20));
    refused(TEST_BIOS, TEST_ENTRY, "codegen_flavor=");
    from_another_build();
    u32(work + 4, BOOT_STATE_VERSION_MIN_READ - 1u);
    refused(TEST_BIOS, TEST_ENTRY, "version");
    from_another_build();
    ram_bytes = sizeof ram;
    refused(TEST_BIOS, TEST_ENTRY, "main_ram=");
    ram_bytes = 2 * 1024 * 1024;

    /* A state from before the record existed is not guessed at. */
    from_another_build();
    assert(test_find_section(work, image_len, BS_SEC_BUILD, &offset, &framed));
    u32(work + offset, 0x7f000001u);
    refused(TEST_BIOS, TEST_ENTRY, "no_build_record");
    from_another_build();
    image_len -= 1;
    refused(TEST_BIOS, TEST_ENTRY, "no_build_record"); /* cut short */
    image_len += 1;

    /* Only game memory is a safe place for another build to resume. */
    static const uint32_t bios_pcs[] = {0xbfc02b8cu, 0x80000500u, 0x8000fffcu, 0x1f800000u, 0u};
    for (unsigned i = 0; i < sizeof bios_pcs / sizeof *bios_pcs; i++) {
        cpu.pc = bios_pcs[i];
        save(&cpu);
        assert(boot_state_check_buffer(image, image_len, TEST_BIOS, TEST_ENTRY, reason, sizeof reason));
        from_another_build();
        refused(TEST_BIOS, TEST_ENTRY, "resume_pc=");
    }
    assert(boot_state_resume_pc_portable(0x80010000u) && boot_state_resume_pc_portable(0x001ffffcu));
    assert(!boot_state_resume_pc_portable(0x80200000u) && !boot_state_resume_pc_portable(0x80010002u));

    cpu.pc = 0x80050044u;
    cards_of_the_state(&cpu, "portable_cards.pst");
    data_version_of_the_state(&cpu);
    game_of_the_state(&cpu);

    free(image);
    free(work);
    puts("portable save states: other builds load, mismatches and BIOS addresses refuse untouched");
    return 0;
}
