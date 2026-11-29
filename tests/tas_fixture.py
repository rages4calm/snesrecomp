"""Original, redistributable 65816 fixture; no commercial image bytes.

Each vblank increments WRAM[0], strobes a standard controller, and increments
WRAM[1] if B is held. A completed six-frame route holding B on frames 1/2 must
therefore retire the two INC sites six and two times respectively.
"""
from pathlib import Path


def make_tas_fixture(path, *, vram_stream=False):
    code = bytearray()

    def emit(*values):
        code.extend(values)

    def branch(opcode, target):
        emit(opcode, (target - (len(code) + 2)) & 255)

    emit(0x78, 0xD8, 0xA9, 0x0F, 0x8D, 0x00, 0x21, 0x9C, 0x00, 0x42)
    if vram_stream:
        # One VRAM word per vblank. Set the cursor only once, so its state
        # must survive a checkpoint rather than being recreated every frame.
        emit(0xA9, 0x80, 0x8D, 0x15, 0x21, 0xA9, 0x10, 0x8D, 0x16, 0x21,
             0x9C, 0x17, 0x21)
    loop = len(code)
    emit(0xAD, 0x12, 0x42)
    branch(0x30, loop)
    wait = len(code)
    emit(0xAD, 0x12, 0x42)
    branch(0x10, wait)
    counter_pc = len(code) + 0x8000
    emit(0xEE, 0x00, 0x00)
    emit(0xA9, 1, 0x8D, 0x16, 0x40, 0x9C, 0x16, 0x40, 0xAD, 0x16, 0x40, 0x29, 1)
    emit(0xF0, 3)
    button_pc = len(code) + 0x8000
    emit(0xEE, 0x01, 0x00)
    emit(0x9C, 0x21, 0x21, 0xAD, 0x01, 0x00, 0x8D, 0x22, 0x21, 0x9C, 0x22, 0x21)
    if vram_stream:
        emit(0xAD, 0x00, 0x00, 0x8D, 0x18, 0x21, 0xA9, 0xA5, 0x8D, 0x19, 0x21)
    branch(0x80, loop)
    image = bytearray(32768)
    image[:len(code)] = code
    image[0x7FC0:0x7FD5] = b"AUTHORED TAS FIXTURE  "
    image[0x7FD5:0x7FDC] = bytes([0x20, 0, 5, 0, 1, 0x33, 0])
    image[0x7FDC:0x7FE0] = bytes([0xFF, 0xFF, 0, 0])
    for offset in (0x7FFA, 0x7FFC, 0x7FFE):
        image[offset:offset+2] = bytes([0, 0x80])
    Path(path).write_bytes(image)
    return {"counter_pc": counter_pc, "button_pc": button_pc}
