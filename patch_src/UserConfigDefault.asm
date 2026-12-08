; 本文件对应 Build-UserConfigDefault.ps1 写出的三十七字节独立函数。
; 只在原生已匹配 -configname= 的分支调用；匹配规则仍由原客户端执行。
; r12b 是当前配置根标志，r15b 是已有显式根参数标志。
; 函数按标准调用约定只读非易失寄存器，以 al 返回结果，调用者再更新 r12b。
; 函数内部仍对原 QString 槽执行一次原生析构，不读取或写入用户配置。

option casemap:none

StubRva EQU 017979D0h
QStringDtorIatRva EQU 00EE7320h

.code
UserConfigDefault PROC FRAME
    sub rsp, 28h
    .allocstack 28h
    .endprolog

    ; 固定编码对应 mov al,r12b，避免汇编器选择等价的不同字节。
    db 044h, 088h, 0E0h
    test r15b, r15b
    jnz SHORT PreserveExplicitRoot
    ; 固定编码对应 xor al,al；未指定根时保留显式目录名称的旧行为。
    db 032h, 0C0h
PreserveExplicitRoot:
    mov byte ptr [rsp+20h], al
    lea rcx, [rbp-69h]

    ; 原导入槽仍为 Qt5Core 的 QString 析构，重算 RIP 相对位移。
    db 0FFh, 015h
    dd QStringDtorIatRva - (StubRva + 1Ch)

    mov al, byte ptr [rsp+20h]
    add rsp, 28h
    ret
UserConfigDefault ENDP
END
