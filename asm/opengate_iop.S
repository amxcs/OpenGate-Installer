.set noreorder
.set noat
.section .text
.globl opengate_iop_entry
opengate_iop_entry:
opengate1_code:
    addiu $sp, $sp, -0x200
    sw $a0, 0x1f4($sp)
    sw $s3, 0x1f0($sp)
    sw $s2, 0x1ec($sp)
    sw $s1, 0x1e8($sp)
    sw $s0, 0x1e4($sp)
    sw $ra, 0x1e0($sp)
    lui $t0, 0xcafe
    ori $t0, $t0, 0xbabe
    sw $t0, 0x100($zero)
    lw $t0, 0x104($zero)
    lui $t1, 0x4742
    ori $t1, $t1, 0x3231
    beq $t0, $t1, 0x5d394
    nop
    sw $t1, 0x104($zero)
    ori $s0, $zero, 0x3a98
    ori $s1, $zero, 0x120
    lui $s2, 0x10
    lw $t0, 0x1f4($sp)
    move $a1, $zero
    lbu $a0, 0xb($t0)
    move $a2, $s0
    jal 0x53e5c
    lui $a3, 0xc
    lui $t0, 0xc
    sw $t0, ($sp)
    sw $s2, 4($sp)
    addiu $t0, $zero, 0x200
    sw $t0, 8($sp)
    sw $zero, 0xc($sp)
    move $a0, $sp
    jal 0x16fc8
    addiu $a1, $zero, 1
    beqz $v0, 0x5d210
    nop
    move $s3, $v0
    jal 0x17170
    move $a0, $s3
    bgez $v0, 0x5d228
    move $a0, $s3
    addiu $s0, $s0, 1
    addiu $s1, $s1, -1
    bnez $s1, 0x5d1e0
    addiu $s2, $s2, 0x200
    lw $t0, 0x1f4($sp)
    move $a1, $zero
    lbu $a0, 0xb($t0)
    ori $a2, $zero, 0x3bb8
    jal 0x53e5c
    lui $a3, 0xc
    lui $t0, 0x87c
    sw $t0, 0x50($sp)
    sw $zero, 0x54($sp)
    sw $t0, 0x58($sp)
    sw $zero, 0x5c($sp)
    sw $t0, 0x60($sp)
    sw $zero, 0x64($sp)
    sw $t0, 0x68($sp)
    sw $zero, 0x6c($sp)
    lui $t0, 0xc
    sw $t0, ($sp)
    lui $t0, 0x1f0
    sw $t0, 4($sp)
    addiu $t0, $zero, 0x90
    sw $t0, 8($sp)
    sw $zero, 0xc($sp)
    addiu $t1, $sp, 0x50
    addiu $t2, $zero, 0x20
    sw $t1, 0x10($sp)
    lui $t0, 0x25
    ori $t0, $t0, 0xe8f0
    sw $t0, 0x14($sp)
    sw $t2, 0x18($sp)
    sw $zero, 0x1c($sp)
    sw $t1, 0x20($sp)
    lui $t0, 0x26
    ori $t0, $t0, 0xffd0
    sw $t0, 0x24($sp)
    sw $t2, 0x28($sp)
    sw $zero, 0x2c($sp)
    sw $t1, 0x30($sp)
    lui $t0, 0x25
    ori $t0, $t0, 0xf0f0
    sw $t0, 0x34($sp)
    sw $t2, 0x38($sp)
    sw $zero, 0x3c($sp)
    sw $t1, 0x40($sp)
    lui $t0, 0x27
    ori $t0, $t0, 0x7d0
    sw $t0, 0x44($sp)
    sw $t2, 0x48($sp)
    sw $zero, 0x4c($sp)
    move $a0, $sp
    jal 0x16fc8
    addiu $a1, $zero, 5
    beqz $v0, 0x5d308
    nop
    move $s0, $v0
    jal 0x17170
    move $a0, $s0
    bgez $v0, 0x5d320
    move $a0, $s0
    b 0x5d394
    nop
opengate2_recovery:
    move $a0, $zero
    addiu $a1, $zero, 0x1000
    jal 0xb1c
    move $a2, $zero
    blez $v0, 0x5d458
    nop
    move $s0, $v0
    lw $s1, 0x1f4($sp)
    lui $t0, 6
    ori $t0, $t0, 0xb3b0
    subu $t1, $s1, $t0
    sltiu $t2, $t1, 0x200
    beqz $t2, 0x5d458
    andi $t2, $t1, 0xf
    bnez $t2, 0x5d458
    nop
    lbu $a0, 0xb($s1)
    move $a1, $zero
    lui $a2, 0
    ori $a2, $a2, 0x3bb9
    addiu $a3, $s0, 0x200
    jal 0x53e5c
    nop
    bnez $v0, 0x5d458
    nop
    lbu $a0, 0xb($s1)
    move $a1, $zero
    lui $a2, 0
    ori $a2, $a2, 0x3bba
    addiu $a3, $s0, 0x400
    jal 0x53e5c
    nop
    bnez $v0, 0x5d458
    nop
    lui $t0, 5
    ori $t0, $t0, 0xd460
    move $t1, $s0
    addiu $t2, $zero, 0x3a
    lw $t3, ($t0)
    addiu $t0, $t0, 4
    sw $t3, ($t1)
    addiu $t1, $t1, 4
    addiu $t2, $t2, -1
    bnez $t2, 0x5d42c
    nop
    jal 0x2f40
    nop
    jr $s0
    nop
    b 0x5d458
    nop
    lui $t0, 6
    ori $t0, $t0, 0xb3b0
    subu $t1, $s1, $t0
    sll $t1, $t1, 6
    lui $t2, 6
    ori $t2, $t2, 0x23b0
    addu $t2, $t2, $t1
    lui $t3, 5
    ori $t3, $t3, 0xd148
    addiu $t4, $zero, 0x100
    lw $t5, ($t3)
    addiu $t3, $t3, 4
    sw $t5, ($t2)
    addiu $t2, $t2, 4
    addiu $t4, $t4, -1
    bnez $t4, 0x5d488
    nop
    lui $t0, 6
    ori $t0, $t0, 0xb3b0
    lui $t2, 6
    ori $t2, $t2, 0x23b0
    addiu $t4, $zero, 0x20
    sw $t2, 4($t0)
    beq $t0, $s1, 0x5d4d4
    nop
    addiu $t5, $zero, -1
