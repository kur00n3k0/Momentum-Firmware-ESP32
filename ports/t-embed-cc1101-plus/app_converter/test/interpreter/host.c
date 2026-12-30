/* Runs the same tests in arm.c and compares with the output of QEMU */
#define _GNU_SOURCE
#include "../../runtime/arm.h"
#include "test.h"
#include <elf.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

uint32_t arm_leave(ArmCpu* cpu, uint32_t address) {
    arm_fault(cpu, address, "left the code");
}
uint32_t arm_slow_load(ArmCpu* cpu, uint32_t address, uint32_t size) {
    (void)size;
    arm_fault(cpu, address, "load");
}
void arm_slow_store(ArmCpu* cpu, uint32_t address, uint32_t size, uint32_t value) {
    (void)size, (void)value;
    arm_fault(cpu, address, "store");
}
uint32_t arm_read_special(uint32_t number) {
    (void)number;
    return 0;
}
void arm_interrupts(bool enable) {
    (void)enable;
}
bool arm_store_exclusive(uint32_t address, uint32_t size, uint32_t expected, uint32_t value) {
    if(memcmp((void*)(uintptr_t)address, &expected, size)) return false;
    memcpy((void*)(uintptr_t)address, &value, size);
    return true;
}
static uint32_t current;
static const char* names;
static const char* name_of(uint32_t index) {
    const char* p = names;
    while(index--) p += strlen(p) + 1;
    return p;
}
void arm_fault(ArmCpu* cpu, uint32_t address, const char* reason) {
    (void)cpu;
    printf("%s at %08x in test %u: %s\n", reason, address, current, name_of(current));
    exit(1);
}

static char* read_file(const char* path, size_t* size) {
    FILE* file = fopen(path, "rb");
    fseek(file, 0, SEEK_END);
    *size = ftell(file);
    rewind(file);
    char* data = calloc(1, *size + 1);
    if(fread(data, 1, *size, file) != *size) exit(2);
    fclose(file);
    return data;
}

static bool is_nan(uint32_t x) {
    return (x & 0x7FFFFFFF) > 0x7F800000;
}

int main(int argc, char** argv) {
    (void)argc;
    size_t size;
    char* elf = read_file(argv[1], &size);
    names = read_file("tests.txt", &size);
    const Elf32_Ehdr* header = (void*)elf;
    uint32_t symbols[4] = {0};
    static const char* const wanted[] = {"run_test", "tests", "tests_end", "state"};
    const Elf32_Shdr* sections = (void*)(elf + header->e_shoff);
    for(int i = 0; i < header->e_phnum; i++) {
        const Elf32_Phdr* p = (void*)(elf + header->e_phoff + i * header->e_phentsize);
        if(p->p_type != PT_LOAD) continue;
        const uint32_t start = p->p_vaddr & ~4095u;
        const uint32_t end = (p->p_vaddr + p->p_memsz + 4095) & ~4095u;
        if(mmap((void*)(uintptr_t)start, end - start, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED) return 2;
        memcpy((void*)(uintptr_t)p->p_vaddr, elf + p->p_offset, p->p_filesz);
        if(p->p_flags & PF_X) {
            arm_code_start = p->p_vaddr;
            arm_code_size = p->p_memsz;
        }
    }
    for(int i = 0; i < header->e_shnum; i++) {
        if(sections[i].sh_type != SHT_SYMTAB) continue;
        const Elf32_Sym* s = (void*)(elf + sections[i].sh_offset);
        const char* strings = elf + sections[sections[i].sh_link].sh_offset;
        for(uint32_t k = 0; k < sections[i].sh_size / sizeof(*s); k++)
            for(int w = 0; w < 4; w++)
                if(!strcmp(strings + s[k].st_name, wanted[w])) symbols[w] = s[k].st_value;
    }
    uint8_t* stack = mmap((void*)0x3E000000, 65536, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    State* state = (State*)(uintptr_t)symbols[3];
    const uint32_t count = (symbols[2] - symbols[1]) / 4;
    size_t expected_size;
    const State* expected = (const State*)read_file(argv[2], &expected_size);
    if(expected_size != (size_t)count * ROUNDS * sizeof(State)) {
        printf("QEMU stopped early: %zu of %zu\n", expected_size / sizeof(State), (size_t)count * ROUNDS);
        return 1;
    }
    uint32_t failed = 0, last = UINT32_MAX;
    for(current = 0; current < count; current++) {
        for(uint32_t round = 0; round < ROUNDS; round++, expected++) {
            State before;
            fill(state, current, round);
            before = *state;
            ArmCpu cpu;
            memset(&cpu, 0, sizeof(cpu));
            cpu.r[0] = symbols[3];
            cpu.r[1] = ((uint32_t*)(uintptr_t)symbols[1])[current];
            cpu.r[13] = (uint32_t)(uintptr_t)stack + 60000;
            cpu.r[14] = ARM_EXIT;
            cpu.r[15] = symbols[0];
            arm_run(&cpu);
            state->r[7] -= (uint32_t)(uintptr_t)state->buffer;
            for(uint32_t i = 0; i < sizeof(State) / 4; i++) {
                const uint32_t a = ((const uint32_t*)state)[i], b = ((const uint32_t*)expected)[i];
                if(a == b || (i < 32 && is_nan(a) && is_nan(b))) continue;
                if(last != current && ++failed < 40) {
                    printf("test %u: %s\n  word %u is %08x, should be %08x, was %08x, apsr %08x -> %08x, should %08x\n",
                           current, name_of(current), i, a, b, ((const uint32_t*)&before)[i],
                           before.apsr, state->apsr, expected->apsr);
                    for(int k = 0; k < 13; k++) printf(" %x", before.r[k]);
                    puts("");
                }
                last = current;
                break;
            }
        }
    }
    printf("%u instructions with %u inputs each, %u differ\n", count, ROUNDS, failed);
    return failed != 0;
}
