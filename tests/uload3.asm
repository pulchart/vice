; Reads a file with the protocol of ULoad Model 3, two bits at a time on CLOCK
; and DATA. The drive takes the time from the edge after which both sides count,
; so this only works when computer and drive run with the right speed.
; $02 track, $03 sector. The file goes to $4000, $fb/$fc is its end, $02 is 0
; after success.

port    = $dd00                 ; bit 7 DATA in, 6 CLOCK in, 5 DATA out, 4 CLOCK out
idle    = $07
clock   = $10
data    = $20
count   = $fd
pairs   = $f7

        * = $c000

        sei
        lda $d011
        pha
        and #$ef                ; no screen, the VIC would stop the CPU
        sta $d011
wait1   bit $d011               ; until the next frame
        bpl wait1
wait2   bit $d011
        bmi wait2

        lda #1                  ; command: read a file
        jsr put
        lda $02
        jsr put
        lda $03
        jsr put
        lda #$00
        sta $fb
        lda #$40
        sta $fc

sector  jsr get
        sta count
        tax
        beq end
        inx
        beq end                 ; $ff is an error
byte    jsr get
        ldy #0
        sta ($fb),y
        inc $fb
        bne next
        inc $fc
next    dec count
        bne byte
        beq sector

end     lda count
        sta $02
        pla
        sta $d011
        cli
        rts

; Send A. The drive reads the pairs 7 5, 6 4, 3 1, 2 0 after 14, 24, 38 and 48 us, low is 1.
put     sta $fe
        ldx #3
pair    lda bits1,x
        and $fe
        beq pair0
        lda #clock
pair0   sta pairs,x
        lda bits2,x
        and $fe
        beq pair1
        lda #data
pair1   ora pairs,x
        ora #idle
        sta pairs,x
        dex
        bpl pair

put1    bit port                ; until CLOCK is low
        bvs put1
        lda #idle+data
        sta port
put2    bit port                ; until CLOCK is high
        bvc put2
        nop
        nop
        lda #idle
        sta port                ; 0
        lda pairs
        sta port                ; 7
        nop
        bit $fe
        lda pairs+1
        sta port                ; 19
        nop
        bit $fe
        lda pairs+2
        sta port                ; 31
        nop
        bit $fe
        lda pairs+3
        sta port                ; 43
        nop
        nop
        nop
        lda #idle
        sta port                ; 55
        jmp pause

bits1   .byt $80, $40, $08, $04 ; on CLOCK
bits2   .byt $20, $10, $02, $01 ; on DATA

; Receive A. The pairs 1 0, 3 2, 5 4, 7 6 change 14, 22, 30, 38 and 48 us after the start.
get     bit port                ; until DATA is low
        bmi get
        lda #idle+clock
        sta port
get1    bit port                ; until DATA is high
        bpl get1
        nop
        nop
        lda #idle
        sta port                ; 0
        nop
        nop
        nop
        nop
        nop
        nop
        nop
        lda port                ; 18
        lsr
        lsr
        eor port                ; 26
        lsr
        lsr
        eor port                ; 34
        lsr
        lsr
        eor port                ; 42
        eor #idle ^ (idle >> 2) ; the output bits of the port
pause   ldx #5
pause1  dex
        bne pause1
        rts
