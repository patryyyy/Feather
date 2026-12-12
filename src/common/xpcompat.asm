; The C++ runtime that ships with the v141_xp toolset calls EncodePointer and DecodePointer, which only exist
; from Windows XP SP2 on. A machine with an earlier XP therefore refuses to start Feather with
; "the procedure entry point DecodePointer could not be located in KERNEL32.dll".
;
; Defining the two import slots here keeps those names out of the import table: the loader no longer has to
; find them, and the runtime calls the identity stubs below. The runtime only uses the pair on pointers it
; stores itself, so encoding and decoding with the same identity changes nothing.

.386
.model flat

.code

featherEncodePointer proc stdcall
    mov eax, [esp + 4]
    ret 4
featherEncodePointer endp

featherDecodePointer proc stdcall
    mov eax, [esp + 4]
    ret 4
featherDecodePointer endp

.data

public __imp__EncodePointer@4
__imp__EncodePointer@4 dd offset featherEncodePointer

public __imp__DecodePointer@4
__imp__DecodePointer@4 dd offset featherDecodePointer

end
