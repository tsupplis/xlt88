; CPU fixtures only. PCE loads this image at zero and the unmodified
; COM or CMD code at 1000:0100. No PC BIOS or guest OS is required.
bits 16
cpu 8086
org 0

times 20h*4 db 0
dw done, 0, dos, 0
times 0e0h*4-($-$$) db 0
dw bdos, 0

; The monitor stops at 0000:0400. A fresh image clears the output and
; completion byte before each run, even if a fixture fails to exit.
times 400h-($-$$) db 0
stop: jmp stop
times 410h-($-$$) db 0
start:
        cli
        cld
        mov ax,1000h
        mov ds,ax
        mov es,ax
        mov ss,ax
        mov sp,0fffeh
        jmp 1000h:100h

bdos:   or cl,cl
        jz done
        push ax
        mov ah,cl
        jmp short output
dos:    push ax
output: push si
        push bx
        cmp ah,2
        je character
        cmp ah,9
        jne stop
        mov si,dx
.next:  lodsb
        cmp al,'$'
        je resume
        call append
        jmp short .next

character:
        mov al,dl
        call append
resume: pop bx
        pop si
        pop ax
        iret

append: mov bx,[cs:length]
        cmp bx,8
        jae stop
        mov [cs:buffer+bx],al
        inc word [cs:length]
        ret

done:   mov byte [cs:complete],1
        jmp stop

times 500h-($-$$) db 0
complete: db 0
length:   dw 0
buffer:   times 8 db 0
