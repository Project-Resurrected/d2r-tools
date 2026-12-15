; Win64, guarded by DirectCommit. RCX/RDX/R8/R9 are the original setter
; arguments. Preserve them and forward the live HitEvents context as well.
EXTERN RecapLifeWrite:PROC
PUBLIC RecapDebit
.code
RecapDebit PROC FRAME
    sub rsp, 48h
    .allocstack 48h
    .endprolog
    mov [rsp+20h], r15  ; game
    mov [rsp+28h], r14  ; attacker
    mov [rsp+30h], rdi  ; active damage block
    mov [rsp+38h], ebx  ; actual operand subtracted from life
    call RecapLifeWrite
    add rsp, 48h
    ret
RecapDebit ENDP
END
