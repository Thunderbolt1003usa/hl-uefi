; Boot-services memory is already mapped. The game has a fixed two MiB stack.
PUBLIC __chkstk
.code
__chkstk PROC
    ret
__chkstk ENDP
END
