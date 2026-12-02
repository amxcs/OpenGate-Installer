/* Position-independent MIPS-I subset, exercised by Unicorn host tests.
 * a0 -> {count, wrapper, gp, argv, descriptors[src,dst,filesz,memsz]...}
 * No stack, loader globals, absolute branches, or external calls after copying. */
.set noreorder
.set noat
.section .text.copy_stub,"ax",@progbits
.global gb_copy_start
.global gb_copy_end
gb_copy_start:
    move $16,$4
    lw $17,0($16)
    addiu $18,$16,16
1:
    lw $8,0($18)
    lw $9,4($18)
    lw $10,8($18)
    lw $11,12($18)
    subu $11,$11,$10
    or $12,$8,$9
    andi $12,$12,3
    bnez $12,3f
    nop
2:
    sltiu $12,$10,4
    bnez $12,3f
    nop
    lw $13,0($8)
    addiu $8,$8,4
    sw $13,0($9)
    addiu $10,$10,-4
    b 2b
    addiu $9,$9,4
3:
    beqz $10,5f
    nop
4:
    lbu $13,0($8)
    addiu $8,$8,1
    sb $13,0($9)
    addiu $10,$10,-1
    bnez $10,4b
    addiu $9,$9,1
5:
    beqz $11,9f
    andi $12,$9,3
    beqz $12,7f
    nop
6:
    sb $0,0($9)
    addiu $9,$9,1
    addiu $11,$11,-1
    beqz $11,9f
    andi $12,$9,3
    bnez $12,6b
    nop
7:
    sltiu $12,$11,4
    bnez $12,8f
    nop
    sw $0,0($9)
    addiu $11,$11,-4
    b 7b
    addiu $9,$9,4
8:
    beqz $11,9f
    nop
    sb $0,0($9)
    addiu $11,$11,-1
    b 8b
    addiu $9,$9,1
9:
    addiu $17,$17,-1
    bnez $17,1b
    addiu $18,$18,16
    move $4,$0
    li $3,100
    syscall
    nop
    li $4,2
    li $3,100
    syscall
    nop
    lw $4,4($16)
    lw $5,8($16)
    li $6,1
    lw $7,12($16)
    li $3,7
    syscall
    nop
10: b 10b
    nop
gb_copy_end:
