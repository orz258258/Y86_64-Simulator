#include "cpu_common.h"

static int valid_opcode(int icode, int ifun)
{
    if (icode > I_POPQ) return 0;
    if (icode == I_ALU) return ifun <= 3;
    if (icode == I_RRMOVQ || icode == I_JMP) return ifun <= 6;
    return ifun == 0;
}

static int valid_registers(const CPU *cpu)
{
    if (cpu->icode == I_IRMOVQ)
        return cpu->rA == RNONE && cpu->rB != RNONE;
    if (cpu->icode == I_PUSHQ || cpu->icode == I_POPQ)
        return cpu->rA != RNONE && cpu->rB == RNONE;
    return cpu->rA != RNONE && cpu->rB != RNONE;
}

void fetch(CPU *cpu)
{
    uint64_t byte0 = read_mem(cpu, cpu->pc, 1);
    if (cpu->stat != AOK) return;
    int op = (int)(byte0 >> 4);
    cpu->icode = op;
    cpu->ifun = (int)(byte0 & 15);
    if (!valid_opcode(op, cpu->ifun)) {
        cpu->stat = INS;
        return;
    }
    if (op == I_HALT) {
        cpu->stat = HLT;
        return;
    }

    uint64_t next = cpu->pc + 1;
    cpu->rA = cpu->rB = RNONE;
    cpu->valC = 0;
    if ((op >= I_RRMOVQ && op <= I_ALU) || op == I_PUSHQ || op == I_POPQ) {
        uint64_t regs = read_mem(cpu, next, 1);
        if (cpu->stat != AOK) return;
        cpu->rA = (int)(regs >> 4);
        cpu->rB = (int)(regs & 15);
        if (!valid_registers(cpu)) {
            cpu->stat = INS;
            return;
        }
        next++;
    }
    if (op == I_IRMOVQ || op == I_RMMOVQ || op == I_MRMOVQ ||
        op == I_JMP || op == I_CALL) {
        cpu->valC = read_mem(cpu, next, 8);
        if (cpu->stat != AOK) return;
        next += 8;
    }
    cpu->valP = next;
}

void decode(CPU *cpu)
{
    int srcA = RNONE, srcB = RNONE;
    switch (cpu->icode) {
    case I_RRMOVQ:
        srcA = cpu->rA;
        break;
    case I_RMMOVQ:
    case I_ALU:
        srcA = cpu->rA;
        srcB = cpu->rB;
        break;
    case I_MRMOVQ:
        srcB = cpu->rB;
        break;
    case I_PUSHQ:
        srcA = cpu->rA;
        srcB = RSP;
        break;
    case I_CALL:
        srcB = RSP;
        break;
    case I_POPQ:
    case I_RET:
        srcA = srcB = RSP;
        break;
    default:
        break;
    }
    cpu->valA = srcA == RNONE ? 0 : cpu->reg[srcA];
    cpu->valB = srcB == RNONE ? 0 : cpu->reg[srcB];
}

static void execute_alu(CPU *cpu)
{
    uint64_t a = cpu->valA, b = cpu->valB;
    uint64_t result;
    int sign_a = (int)(a >> 63), sign_b = (int)(b >> 63);
    switch (cpu->ifun) {
    case 0: result = b + a; break;
    case 1: result = b - a; break;
    case 2: result = b & a; break;
    case 3: result = b ^ a; break;
    default: cpu->stat = INS; return;
    }
    cpu->valE = result;
    cpu->zf = result == 0;
    cpu->sf = (int)(result >> 63);
    cpu->of = (cpu->sf != sign_b) &&
              ((cpu->ifun == 0 && sign_a == sign_b) ||
               (cpu->ifun == 1 && sign_a != sign_b));
}

void execute(CPU *cpu)
{
    int op = cpu->icode;
    cpu->valE = 0;
    cpu->cnd = 0;
    if (op == I_RRMOVQ || op == I_JMP)
        cpu->cnd = check_cond(cpu, cpu->ifun);

    switch (op) {
    case I_RRMOVQ:
        cpu->valE = cpu->valA;
        break;
    case I_IRMOVQ:
        cpu->valE = cpu->valC;
        break;
    case I_RMMOVQ:
    case I_MRMOVQ:
        cpu->valE = cpu->valB + cpu->valC;
        break;
    case I_ALU:
        execute_alu(cpu);
        break;
    case I_PUSHQ:
    case I_CALL:
        cpu->valE = cpu->valB - 8;
        break;
    case I_POPQ:
    case I_RET:
        cpu->valE = cpu->valB + 8;
        break;
    default:
        break;
    }
}

void memory_stage(CPU *cpu)
{
    cpu->valM = 0;
    switch (cpu->icode) {
    case I_RMMOVQ:
    case I_PUSHQ:
        write_mem(cpu, cpu->valE, 8, cpu->valA);
        break;
    case I_CALL:
        write_mem(cpu, cpu->valE, 8, cpu->valP);
        break;
    case I_MRMOVQ:
        cpu->valM = read_mem(cpu, cpu->valE, 8);
        break;
    case I_POPQ:
    case I_RET:
        cpu->valM = read_mem(cpu, cpu->valA, 8);
        break;
    default:
        break;
    }
}

void write_back(CPU *cpu)
{
    int dstE = RNONE, dstM = RNONE;
    switch (cpu->icode) {
    case I_RRMOVQ:
        if (cpu->cnd) dstE = cpu->rB;
        break;
    case I_IRMOVQ:
    case I_ALU:
        dstE = cpu->rB;
        break;
    case I_MRMOVQ:
        dstM = cpu->rA;
        break;
    case I_PUSHQ:
    case I_CALL:
    case I_RET:
        dstE = RSP;
        break;
    case I_POPQ:
        dstE = RSP;
        dstM = cpu->rA;
        break;
    default:
        break;
    }
    if (dstE != RNONE) cpu->reg[dstE] = cpu->valE;
    if (dstM != RNONE) cpu->reg[dstM] = cpu->valM;
}

void update_pc(CPU *cpu)
{
    if (cpu->icode == I_CALL || (cpu->icode == I_JMP && cpu->cnd))
        cpu->pc = cpu->valC;
    else if (cpu->icode == I_RET)
        cpu->pc = cpu->valM;
    else
        cpu->pc = cpu->valP;
}
