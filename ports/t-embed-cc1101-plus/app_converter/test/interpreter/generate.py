#!/usr/bin/env python3
"""Random instructions for the comparison of arm.c with QEMU, see run.sh"""
import random
import re
import sys

random.seed(int(sys.argv[2]) if len(sys.argv) > 2 else 1)
COUNT = int(sys.argv[1]) if len(sys.argv) > 1 else 40

R = random.choice
low = lambda: f"r{random.randrange(6)}"
reg = lambda: f"r{R([0, 1, 2, 3, 4, 5, 8, 9, 10, 11, 12])}"
f32 = lambda: f"s{random.randrange(32)}"
imm = lambda top: random.randint(0, top)
SHIFTS = [
    lambda: "",
    lambda: f", lsl #{random.randint(1, 31)}",
    lambda: f", lsr #{random.randint(1, 32)}",
    lambda: f", asr #{random.randint(1, 32)}",
    lambda: f", ror #{random.randint(1, 31)}",
    lambda: ", rrx",
]
shift = lambda: R(SHIFTS)()
s = lambda: R(["", "s"])


def modified():
    byte = random.randint(0, 255)
    kind = random.randrange(5)
    if kind == 0:
        return byte
    if kind == 1:
        return byte << 16 | byte
    if kind == 2:
        return byte << 24 | byte << 8
    if kind == 3:
        return byte * 0x01010101
    value, n = 0x80 | byte & 0x7F, random.randint(8, 31)
    return (value >> n | value << (32 - n)) & 0xFFFFFFFF


def distinct(n, f=reg):
    result = []
    while len(result) < n:
        x = f()
        if x not in result:
            result.append(x)
    return result


def bitfield(op):
    lsb = random.randint(0, 31)
    return f"{op} {reg()}, {reg()}, #{lsb}, #{random.randint(1, 32 - lsb)}"


def register_list(n=None):
    names = sorted(distinct(n or random.randint(2, 6)), key=lambda x: int(x[1:]))
    return "{" + ", ".join(names) + "}"


# r7 points into the buffer, r6 is a small index
T = [
    lambda: f"{R(['lsls', 'lsrs', 'asrs'])} {low()}, {low()}, #{random.randint(1, 31)}",
    lambda: f"{R(['lsrs', 'asrs'])} {low()}, {low()}, #32",
    lambda: f"{R(['adds', 'subs'])} {low()}, {low()}, {low()}",
    lambda: f"{R(['adds', 'subs'])} {low()}, {low()}, #{imm(7)}",
    lambda: f"{R(['adds', 'subs'])} {low()}, #{imm(255)}",
    lambda: f"{R(['movs', 'cmp'])} {low()}, #{imm(255)}",
    lambda: (lambda d: f"{R(['ands', 'eors', 'lsls', 'lsrs', 'asrs', 'adcs', 'sbcs', 'rors', 'orrs', 'bics'])}"
             f" {d}, {d}, {low()}")(low()),
    lambda: f"{R(['tst', 'cmp', 'cmn'])} {low()}, {low()}",
    lambda: f"{R(['mvns', 'uxtb', 'uxth', 'sxtb', 'sxth', 'rev', 'rev16', 'revsh'])} {low()}, {low()}",
    lambda: f"rsbs {low()}, {low()}, #0",
    lambda: (lambda d: f"muls {d}, {low()}, {d}")(low()),
    lambda: f"mov {reg()}, {reg()}",
    lambda: f"add {reg()}, {reg()}",
    lambda: f"cmp {reg()}, {reg()}",
    lambda: f"{R(['and', 'bic', 'orr', 'orn', 'eor', 'add', 'adc', 'sbc', 'sub', 'rsb'])}{s()}.w"
    f" {reg()}, {reg()}, {reg()}{shift()}",
    lambda: f"mvn{s()}.w {reg()}, {reg()}{shift()}",
    lambda: f"{R(['tst', 'teq', 'cmp', 'cmn'])}.w {reg()}, {reg()}{shift()}",
    lambda: f"{R(['and', 'bic', 'orr', 'orn', 'eor', 'add', 'adc', 'sbc', 'sub', 'rsb'])}{s()}.w"
    f" {reg()}, {reg()}, #{modified()}",
    lambda: f"{R(['mov', 'mvn'])}{s()}.w {reg()}, #{modified()}",
    lambda: f"{R(['tst', 'teq', 'cmp', 'cmn'])}.w {reg()}, #{modified()}",
    lambda: f"{R(['addw', 'subw'])} {reg()}, {reg()}, #{imm(4095)}",
    lambda: f"{R(['movw', 'movt'])} {reg()}, #{imm(65535)}",
    lambda: bitfield(R(["ubfx", "sbfx", "bfi"])),
    lambda: (lambda l: f"bfc {reg()}, #{l}, #{random.randint(1, 32 - l)}")(imm(31)),
    lambda: f"ssat {reg()}, #{random.randint(1, 32)}, {reg()}{R(['', ', lsl #3', ', asr #5'])}",
    lambda: f"usat {reg()}, #{random.randint(0, 31)}, {reg()}{R(['', ', lsl #3', ', asr #5'])}",
    lambda: f"{R(['lsl', 'lsr', 'asr', 'ror'])}{s()}.w {reg()}, {reg()}, {reg()}",
    lambda: f"{R(['lsl', 'lsr', 'asr', 'ror'])}{s()}.w {reg()}, {reg()}, r6",
    lambda: f"{R(['sxtab', 'uxtab', 'sxtah', 'uxtah', 'sxtab16', 'uxtab16'])} {reg()}, {reg()}, {reg()}"
    f"{R(['', ', ror #8', ', ror #16', ', ror #24'])}",
    lambda: f"{R(['sxtb', 'uxtb', 'sxth', 'uxth', 'sxtb16', 'uxtb16'])}{R(['.w', ''])} {reg()}, {reg()}"
    f"{R([', ror #8', ', ror #16', ', ror #24'])}".replace("b16.w", "b16"),
    lambda: f"{R(['rev.w', 'rev16.w', 'revsh.w', 'rbit', 'clz'])} {reg()}, {reg()}",
    lambda: f"{R(['qadd', 'qsub'])} {reg()}, {reg()}, {reg()}",
    lambda: f"{R(['pkhbt'])} {reg()}, {reg()}, {reg()}{R(['', ', lsl #7'])}",
    lambda: f"pkhtb {reg()}, {reg()}, {reg()}, asr #{random.randint(1, 32)}",
    lambda: f"mul {reg()}, {reg()}, {reg()}",
    lambda: f"{R(['mla', 'mls', 'smlabb', 'smlabt', 'smlatb', 'smlatt', 'smlawb', 'smlawt', 'smlad', 'smladx', 'smlsd', 'smlsdx', 'smmla', 'smmlar'])}"
    f" {reg()}, {reg()}, {reg()}, {reg()}",
    lambda: f"{R(['smulbb', 'smulbt', 'smultb', 'smultt', 'smulwb', 'smulwt', 'smuad', 'smuadx', 'smusd', 'smmul', 'smmulr'])}"
    f" {reg()}, {reg()}, {reg()}",
    lambda: "{} {}, {}, {}, {}".format(
        R(["umull", "smull", "umlal", "smlal", "umaal", "smlalbb", "smlaltt", "smlalbt", "smlald", "smlaldx"]),
        *distinct(2), reg(), reg()),
    lambda: f"{R(['udiv', 'sdiv'])} {reg()}, {reg()}, {reg()}",
    # Conditions
    lambda: "it {0}\n mov{0} {1}, {2}".format(COND(), reg(), reg()),
    lambda: (lambda c, d: f"ite {c}\n add{c} {low()}, {low()}, #1\n lsl{d} {low()}, {low()}, #3")(*PAIR()),
    lambda: (lambda c, d: f"ittee {c}\n add{c}.w {reg()}, {reg()}, {reg()}\n movw{c} {reg()}, #1234\n"
             f" sub{d} {low()}, {low()}, {low()}\n eor{d} {reg()}, {reg()}, #3")(*PAIR()),
    lambda: f"b{COND()}.n 1f\n movs {low()}, #1\n1:",
    lambda: f"b{COND()}.w 1f\n movs {low()}, #1\n1:",
    lambda: f"{R(['cbz', 'cbnz'])} r{R([0, 1, 2, 6])}, 1f\n movs r3, #1\n1:",
    lambda: "b.n 1f\n movs r0, #1\n1:",
    lambda: "b.w 1f\n movs r0, #1\n1:",
    lambda: "tbb [pc, r6]\n9: .rept 16\n .byte (8f-9b)/2\n .endr\n movs r0, #7\n8:",
    lambda: "tbh [pc, r6, lsl #1]\n9: .rept 16\n .short (8f-9b)/2\n .endr\n movs r0, #7\n8:",
    lambda: "adr.w r0, 1f\n ldr r1, [r0]\n subs r0, r0, r0\n b 2f\n .align 2\n1: .word 0x12345678\n2:",
    lambda: f"mov r5, lr\n bl 1f\n b 2f\n1: movs {R(['r0', 'r1'])}, #5\n bx lr\n2: mov lr, r5\n movs r5, #0",
    # Memory
    lambda: f"{R(['ldr', 'str'])} {low()}, [r7, #{4 * imm(20)}]",
    lambda: f"{R(['ldrb', 'strb'])} {low()}, [r7, #{imm(31)}]",
    lambda: f"{R(['ldrh', 'strh'])} {low()}, [r7, #{2 * imm(31)}]",
    lambda: f"{R(['ldr', 'str', 'ldrb', 'strb', 'ldrh', 'strh', 'ldrsb', 'ldrsh'])} {low()}, [r7, r6]",
    lambda: f"{R(['ldr', 'str', 'ldrb', 'strb', 'ldrh', 'strh', 'ldrsb', 'ldrsh'])}.w {reg()}, [r7, r6, lsl #{imm(3)}]",
    lambda: f"{R(['ldr', 'str', 'ldrb', 'strb', 'ldrh', 'strh', 'ldrsb', 'ldrsh'])}.w {reg()}, [r7, #{R(['', '-'])}{imm(120)}]",
    lambda: f"mov lr, r7\n{R(['ldr', 'str', 'ldrb', 'strb', 'ldrh', 'strh', 'ldrsb', 'ldrsh'])} {reg()}, "
    + R(["[r7, #{0}]!", "[r7], #{0}", "[r7, #-{0}]!", "[r7], #-{0}"]).format(random.randint(1, 120))
    + "\n subs r7, r7, lr",
    lambda: "{} {}, {}, [r7, #{}]".format(R(["ldrd", "strd"]), *distinct(2), 4 * random.randint(-25, 25)),
    lambda: "mov lr, r7\n{} {}, {}, {}\n subs r7, r7, lr".format(
        R(["ldrd", "strd"]), *distinct(2),
        R(["[r7, #{}]!", "[r7], #{}"]).format(4 * random.randint(1, 25))),
    lambda: f"mov lr, r7\n{R(['ldm', 'stm', 'ldmdb', 'stmdb'])} r7!, {register_list()}\n subs r7, r7, lr",
    lambda: f"{R(['ldm', 'stm', 'ldmdb', 'stmdb'])}.w r7, {register_list()}",
    lambda: "mov lr, r7\n stm r7!, {r0, r2, r5}\n ldm r7!, {r1, r3, r4}\n subs r7, r7, lr",
    lambda: "push {r0-r5}\n add r0, sp, #8\n ldm r0, {r1, r2}\n rsb.w r0, r0, r0\n str r3, [sp, #4]\n ldr r5, [sp, #4]\n add sp, #24",
    lambda: "push {r1-r7}\n pop {r0-r6}\n movs r6, #3",
    lambda: "push.w {r1, r8, r10}\n sub sp, #8\n add sp, #8\n pop.w {r3, r9, r12}",
    lambda: "ldrex r0, [r7, #8]\n strex r1, r2, [r7, #8]",
    lambda: "ldrexb r0, [r7]\n strexb r1, r2, [r7]\n ldrexh r3, [r7]\n strexh r4, r5, [r7]",
    # Floating point
    lambda: f"{R(['vadd', 'vsub', 'vmul', 'vnmul', 'vdiv', 'vmla', 'vmls', 'vnmla', 'vnmls', 'vfma', 'vfms', 'vfnma', 'vfnms'])}.f32"
    f" {f32()}, {f32()}, {f32()}",
    lambda: f"{R(['vadd', 'vsub', 'vmul', 'vdiv', 'vfma', 'vfms'])}.f32 {f32()}, {f32()}, {f32()}",
    lambda: f"{R(['vabs', 'vneg', 'vsqrt', 'vmov'])}.f32 {f32()}, {f32()}",
    lambda: f"{R(['vcmp', 'vcmpe'])}.f32 {f32()}, {R([f32(), '#0'])}\n vmrs apsr_nzcv, fpscr",
    lambda: f"vcvt.{R(['s32', 'u32'])}.f32 {f32()}, {f32()}",
    lambda: f"vcvtr.{R(['s32', 'u32'])}.f32 {f32()}, {f32()}",
    lambda: f"vcvt.f32.{R(['s32', 'u32'])} {f32()}, {f32()}",
    lambda: (lambda d: f"vcvt.{R(['s32.f32', 'u32.f32', 'f32.s32', 'f32.u32'])} {d}, {d}, #{random.randint(1, 32)}")(f32()),
    lambda: (lambda d: f"vcvt.{R(['s16.f32', 'u16.f32', 'f32.s16', 'f32.u16'])} {d}, {d}, #{random.randint(1, 16)}")(f32()),
    lambda: f"vmov.f32 {f32()}, #{R([1.0, -2.0, 0.5, 31.0, -0.125, 10.0])}",
    lambda: f"vmov {f32()}, {reg()}\n vmov {reg()}, {f32()}",
    lambda: "vmov {}, {}, d{}\n vmov d{}, {}, {}".format(*distinct(2), imm(15), imm(15), reg(), reg()),
    lambda: f"{R(['vldr', 'vstr'])} {f32()}, [r7, #{4 * random.randint(-20, 20)}]",
    lambda: f"{R(['vldr', 'vstr'])} d{imm(15)}, [r7, #{4 * random.randint(-20, 20)}]",
    lambda: f"mov lr, r7\n{R(['vldmia', 'vstmia', 'vldmdb', 'vstmdb'])} r7!, {R(['{s3-s8}', '{d4-d7}', '{s31}'])}\n subs r7, r7, lr",
    lambda: "vpush {s16-s20}\n vpop {s1-s5}",
]
CONDS = ["eq", "ne", "cs", "cc", "mi", "pl", "vs", "vc", "hi", "ls", "ge", "lt", "gt", "le"]
COND = lambda: R(CONDS)


def PAIR():
    i = random.randrange(14)
    return CONDS[i], CONDS[i ^ 1]


def tidy(text):
    """The suffix .w is not accepted where there is only one encoding"""
    text = re.sub(r"\b((?:adc|sbc)s?)\.w (\w+, \w+, #)", r"\1 \2", text)
    return re.sub(r"\b((?:ld|st)r\w*)\.w (\w+, \[r7, #-)", r"\1 \2", text)


tests = [tidy(t()) for t in T for _ in range(COUNT)]
out = [".syntax unified", ".thumb", ".cpu cortex-m4", ".fpu fpv4-sp-d16", ".text"]
for i, t in enumerate(tests):
    save = "lr" in t or "bl " in t
    out += [".align 2", ".thumb_func", f"t{i}:"]
    if save:
        out += [" str lr, [sp, #-8]!", " " + t, " ldr lr, [sp], #8", " bx lr"]
    else:
        out += [" " + t, " bx lr"]
out += [".section .rodata", ".align 2", ".global tests, tests_end", "tests:"]
out += [f" .word t{i}" for i in range(len(tests))] + ["tests_end:"]
sys.stdout.write("\n".join(out) + "\n")
with open("tests.txt", "w") as file:
    file.write("\0".join(tests))
