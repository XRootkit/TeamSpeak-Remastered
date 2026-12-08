; 独立展示层引导。保留原调用参数，资源不可用时继续原客户端外观。
BITS 64
DEFAULT REL
%ifndef UI_RVA
    %error 请提供独立展示节的虚拟地址 UI_RVA
%endif
ORG UI_RVA

%define MODULE_FILENAME (payload_header + 0xEE5430 - UI_RVA)
%define MODULE_HANDLE   (payload_header + 0xEE5530 - UI_RVA)
%define LOAD_LIBRARY    (payload_header + 0xEE55B8 - UI_RVA)
%define GET_EXPORT      (payload_header + 0xEE55C0 - UI_RVA)

payload_header:
    db 'TS3SKIN',0
    dd 1, payload_end-$$
    dd toolbar_wrapper-$$, toolbar_wrapper_end-$$, toolbar_unwind-$$
    dd icon_wrapper-$$, icon_wrapper_end-$$, icon_unwind-$$
    dd resolve_ui-$$, resolve_ui_end-$$, resolve_unwind-$$
    dd 0,0,0

ALIGN 16, db 0x90
toolbar_wrapper:
    push rbx
    sub rsp,0x20
    mov rbx,rcx
    ; 原有齿轮创建函数完整执行，原点击槽、菜单与输入页定位均不变。
    call 0x16770B0
    lea rcx,[rel initialize_name]
    call resolve_ui
    test rax,rax
    jz .finished
    mov rcx,rbx
    call rax
.finished:
    add rsp,0x20
    pop rbx
    ret
toolbar_wrapper_end:

ALIGN 16, db 0x90
icon_wrapper:
    sub rsp,0x48
    mov [rsp+0x30],rcx
    mov [rsp+0x38],rdx
    lea rcx,[rel initialize_icons_name]
    call resolve_ui
    mov rcx,[rsp+0x30]
    mov rdx,[rsp+0x38]
    test rax,rax
    jz .original
    ; 独立模块仍调用原生图标管理器，只提供外部视觉资源包路径。
    call rax
    jmp .finished
.original:
    call 0x1EEC60
.finished:
    add rsp,0x48
    ret
icon_wrapper_end:

ALIGN 16, db 0x90
resolve_ui:
    push rbx
    sub rsp,0x430
    mov rbx,rcx
    xor ecx,ecx
    lea rdx,[rsp+0x20]
    mov r8d,512
    call [rel MODULE_FILENAME]
    test eax,eax
    jz .failed
    cmp eax,512
    jae .failed
.find_directory:
    dec eax
    js .failed
    cmp word [rsp+0x20+rax*2],0x5C
    jne .find_directory
    inc eax
    lea ecx,[eax+dll_path_chars]
    cmp ecx,512
    ja .failed
    lea r10,[rel dll_path]
    lea r11,[rsp+0x20+rax*2]
.copy_path:
    movzx ecx,word [r10]
    mov [r11],cx
    add r10,2
    add r11,2
    test cx,cx
    jnz .copy_path
    lea rcx,[rsp+0x20]
    call [rel MODULE_HANDLE]
    test rax,rax
    jnz .find_export
    lea rcx,[rsp+0x20]
    call [rel LOAD_LIBRARY]
    test rax,rax
    jz .failed
.find_export:
    mov rcx,rax
    mov rdx,rbx
    call [rel GET_EXPORT]
    jmp .finished
.failed:
    xor eax,eax
.finished:
    add rsp,0x430
    pop rbx
    ret
resolve_ui_end:

ALIGN 4, db 0
toolbar_unwind: db 1,5,2,0,5,0x32,1,0x30
icon_unwind: db 1,4,1,0,4,0x82,0,0
resolve_unwind: db 1,8,3,0,8,1,0x86,0,1,0x30,0,0
initialize_name: db 'Ts3UiInitialize',0
initialize_icons_name: db 'Ts3UiInitializeIcons',0
dll_path: dw 'u','i','_','l','a','y','e','r',0x5C,'M','a','c','L','i','g','h','t','U','i','.','d','l','l',0
dll_path_chars equ ($-dll_path)/2
payload_end:
