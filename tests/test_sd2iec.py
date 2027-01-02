"""The sd2iec as a drive, with the firmware of a release and a FAT card.

As in test_boot.py a program ends VICE through the debug cartridge. Here its
exit code is also a result that the program has measured.
"""

import datetime
import itertools
import os
import re
import socket
import struct
import subprocess
import tempfile
import time
import unittest
import unittest.mock

from test_boot import BIN, PASSED, ROOT, tool

FIRMWARE = os.environ.get("SD2IEC_FIRMWARE", os.path.join(ROOT, "obj", "firmware"))
CARTRIDGE = {"x64sc": "poke 55295,", "x128": "bank 15:poke 55295,", "xvic": "poke 37135,", "xplus4": "poke 64975,",
             "x64dtv": "poke 55295,", "xscpu64": "poke 55295,", "xpet": "poke 35839,",
             "xcbm2": "poke 56063,", "xcbm5x0": "poke 56063,"}


BOARDS = "larsp", "larsp-lcd", "larsp-oled", "evo2", "evo2-lcd", "evo2-oled", "plus", "sw1", "sw2", "petSD+", "cbmSDmini"
RESOURCES = {"petSD+": "SD2IECPetSDPlus", "cbmSDmini": "SD2IECCbmSDMini"}
NO_CLOCK = "larsp-lcd", "larsp-oled", "sw1"
CLOCKS = "DS1307", "DS3231", "PCF8583", "none"
PCF8583_BOARDS = "larsp", "sw2", "petSD+"
MENU_BOARDS = "petSD+", "cbmSDmini"                # the bus is a setting in the EEPROM

PROMPT = rb"\(C:\$[0-9a-f]+\) $"
KEY = rb"Stop on  exec e5cd.*" + PROMPT            # the KERNAL waits for a key, so the computer has started
STARTED = ("until e5cd", KEY), ("break e5cd", PROMPT)


def firmware(board):
    names = [name for name in os.listdir(FIRMWARE) if name.endswith("-%s.bin" % board)]
    return os.path.join(FIRMWARE, names[0])


def rom_option(board):
    return "-dossd2iec" + board.replace("-", "").replace("+", "plus").lower()


def connect(port):
    """Connect to VICE, which may still be starting."""
    end = time.monotonic() + 20
    while True:
        try:
            return socket.create_connection(("127.0.0.1", port), timeout=20)
        except ConnectionRefusedError:
            if time.monotonic() > end:
                raise
            time.sleep(0.05)


def drive_code(crc):
    """Two bytes with this CRC."""
    for code in range(65536):
        value = 0xffff
        for byte in code.to_bytes(2, "little"):
            value ^= byte
            for _ in range(8):
                value = value >> 1 ^ (0xa001 if value & 1 else 0)
        if value == crc:
            return code.to_bytes(2, "little")


class Sd2iec(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.directory = directory.name
        self.card = self.new_card("card.img")
        home = unittest.mock.patch.dict(os.environ, HOME=self.directory)      # for the files of VICE
        home.start()
        self.addCleanup(home.stop)

    def path(self, name):
        return os.path.join(self.directory, name)

    def new_card(self, name):
        subprocess.run(["mkfs.fat", "-C", "-F16", "-s1", self.path(name), "16384"], check=True, capture_output=True)
        return self.path(name)

    def put(self, card, name, data):
        subprocess.run(["mcopy", "-o", "-i", card, "-", "::/" + name], input=data, check=True)

    def disk_image(self, name, content):
        """A D64 on the card with the file "inside"."""
        with open(self.path("file"), "wb") as f:
            f.write(content)
        tool("c1541", "-format", "test,01", "d64", self.path("disk.d64"), "-write", self.path("file"), "inside", check=True)
        with open(self.path("disk.d64"), "rb") as f:
            self.put(self.card, name, f.read())

    def get_file(self, card, name):
        """The content of a file with the 26 byte header of P00 and S00."""
        data = subprocess.run(["mcopy", "-i", card, "::/" + name, "-"], check=True, capture_output=True).stdout
        self.assertEqual(data[:7], b"C64File")
        return data[26:]

    def program(self, computer, *lines):
        source = "".join("%d %s\n" % (10 * number, line) for number, line in enumerate(lines, 1))
        basic = {"x128": "-w70", "xplus4": "-w3", "xpet": "-w40", "xcbm2": "-w40", "xcbm5x0": "-w40"}.get(computer, "-w2")
        tool("petcat", basic, "-o", self.path("program"), input=source.replace("exit", CARTRIDGE[computer]),
             text=True, check=True)
        with open(self.path("program"), "rb") as f:
            return f.read()

    def drive(self, unit, board, card=None, *options):
        card = ["-drive%dsd2ieccard" % unit, card or self.card]
        return ["-drive%dtype" % unit, "5344", "-drive%dtruedrive" % unit, *card,
                "-drive%dsd2iecboard" % unit, str(BOARDS.index(board)), rom_option(board), firmware(board), *options]

    def run_vice(self, computer, *options, unit=8, cycles=60000000):
        memory = ["-memory", "all"] if computer == "xvic" else []
        # root of the container can write everything, but not without this capability
        return tool("/usr/bin/setpriv", "--bounding-set", "-dac_override", os.path.join(BIN, computer), "-default", *memory, "-warp", "-debugcart", "-limitcycles", str(cycles), *options,
                    "-keybuf", 'load"program*",%d\\nrun\\n' % unit, "-keybuf-delay", "5")

    def check(self, computer, options, *lines, unit=8, result=PASSED):
        self.put(self.card, "PROGRAM.PRG", self.program(computer, *lines))
        output = self.run_vice(computer, *options, unit=unit)
        if result is not None:
            self.assertEqual(output.returncode, result, output.stdout[-2000:])
        return output

    def load(self, computer, board, unit=8):
        self.check(computer, self.drive(unit, board), "if peek(%d)<>%d then end" % ({"xplus4": 174, "xpet": 212}.get(computer, 186), unit),
                   "exit %d" % PASSED, unit=unit)

    def test_boards(self):
        for board in BOARDS:
            if board not in MENU_BOARDS:
                with self.subTest(board=board):
                    self.load("x64sc", board)

    def test_menu(self):
        """The menu on the display sets the bus, the EEPROM keeps it. The device number is 11 at first."""
        def press(button, screen):
            return ("sd2iec 11 " + button, PROMPT), ("ignore 1 $20", PROMPT), ("x", irq), ("sd2iec 11", screen + rb".*" + PROMPT)

        irq = rb"Stop on  exec ea31.*" + PROMPT
        for board in MENU_BOARDS:
            with self.subTest(board=board):
                options = self.drive(11, board)
                self.monitor(options, STARTED[0], ("break ea31", PROMPT),
                             *press("select", rb"_xit menu *\nBrowse files *\nConfigure drives"),
                             *press("prev", rb"\n_djust brightness"), *press("prev", rb"\n_djust LCD contrast"),
                             *press("prev", rb"_elect IEC/IEEE-488"), *press("select", rb"_EC *\nIEEE-488"),
                             *press("select", rb"Save settings.*\n_es *\nno"), *press("select", rb"_elect IEC/IEEE"),
                             *press("next", rb"_djust LCD"), *press("next", rb"_djust bright"),
                             *press("next", rb"_xit menu"), *press("select", rb"Device ID: #11 +IEC"), ("quit", None))
                self.check("x64sc", options, "exit %d" % PASSED, unit=11)
                other = MENU_BOARDS[board == MENU_BOARDS[0]]
                with open(self.path("no-name.ini"), "w") as settings:
                    settings.write('[C64SC]\nEEPROMName%s=""\n' % RESOURCES[other])
                self.monitor(options + [rom_option(other), firmware(other), "-addconfig", self.path("no-name.ini")], STARTED[0],
                             ('resourceset "Drive11SD2IECBoard" "%d"' % BOARDS.index(other), PROMPT), ("break ea31", PROMPT),
                             ("ignore 1 $200", PROMPT), ("x", irq), ("sd2iec 11", rb"Device ID: #11 +IEEE"), ("quit", None))

    def test_clock(self):
        """The clock has the time of the computer until the drive gets another one."""
        def read_clock(computer, board, unit, chip):
            card = self.new_card("%s-%d.img" % (board, chip))
            self.put(card, "PROGRAM.PRG", self.program(
                computer, 'open 1,%d,15:open 2,%d,2,"t,s,w"' % (unit, unit), "gosub 70",
                'print#1,"t-wi1985-06-15t12:00:00":gosub 70', 'print#1,"t-wi2096-02-29t02:30:15":gosub 70',
                "close 2", "exit %d" % PASSED,
                'print#1,"t-ri"', "get#1,a$:s=st:print#2,a$;:if s=0 then 80", "return"))
            output = self.run_vice(computer, *self.drive(unit, board, card), "-drive%dsd2iecclock" % unit, str(chip), unit=unit)
            self.assertEqual(output.returncode, PASSED, output.stdout[-2000:])
            return self.get_file(card, "t.S00").decode().split("\r")

        for board, chip in itertools.product(BOARDS, range(len(CLOCKS))):
            if board == "cbmSDmini" or (board in NO_CLOCK and chip):
                continue                                        # the first has only IEEE-488 with a new EEPROM
            with self.subTest(board=board, chip=CLOCKS[chip]):
                now = datetime.datetime.now()
                before, summer, after = read_clock(*(("xpet", board, 11) if board in MENU_BOARDS else ("x64sc", board, 8)), chip)[:3]
                if board in NO_CLOCK or CLOCKS[chip] == "none" or (CLOCKS[chip] == "PCF8583" and board not in PCF8583_BOARDS):
                    self.assertRegex(before, "^30,")
                    continue
                difference = datetime.datetime.strptime(before[:19], "%Y-%m-%dT%H:%M:%S") - now
                self.assertLess(abs(difference.total_seconds()), 30)
                self.assertRegex(summer, "^(19|20)85-06-15T12:00:0[0-4] SAT")          # a DS chip has no century
                self.assertRegex(after, "^2096-02-29T02:30:1[5-9] WED")

    def test_card_size(self):
        """DI gives the number of sectors of the card. Firmware 1.208.3 reads it one byte too early."""
        os.remove(self.card)
        subprocess.run(["mkfs.fat", "-C", "-F32", self.card, "262144"], check=True, capture_output=True)
        self.check("x64sc", self.drive(8, "larsp"), 'open 15,8,15:open 2,8,2,"#"',
                   'print#15,"di"chr$(2)chr$(0)chr$(0):print#15,"b-p 2 4":f=1:n=0',
                   "for i=1 to 4:get#2,a$:n=n+f*asc(a$+chr$(0)):f=f*256:next",
                   "if n=524288 or n=2048 then exit %d" % PASSED, "exit 1")

    def test_saved_address(self):
        """XW keeps the address, each board starts with it."""
        for board in BOARDS:
            with self.subTest(board=board):
                computer, unit = ("xpet", 11) if board in MENU_BOARDS else ("x64sc", 8)
                options = self.drive(unit, board) + [o for n in range(8, 12) if n != unit for o in ("-drive%dtype" % n, "0")]
                self.check(computer, options, 'open 15,%d,15,"u0>"+chr$(10):close 15' % unit,
                           'open 15,10,15,"xw":input#15,a:if a=3 then exit %d' % PASSED, "exit 1", unit=unit)
                self.check(computer, options, "exit %d" % PASSED, unit=10)

    def test_brightness(self):
        """The menu finds the PWM chip of the petSD+ and changes the light and the contrast of its display."""
        def press(button, screen):
            return ("sd2iec 11 " + button, PROMPT), ("ignore 1 $20", PROMPT), ("x", irq), ("sd2iec 11", screen + rb".*" + PROMPT)

        irq = rb"Stop on  exec ea31.*" + PROMPT
        self.monitor(self.drive(11, "petSD+"), STARTED[0], ("break ea31", PROMPT), *press("select", rb"_xit menu"),
                     *press("prev", rb"\n_djust brightness"), *press("select", rb"Adjust brightness *\n\["),
                     *press("prev", rb"Brightness 254 of 255"), *press("prev", rb"Brightness 253 of 255"), ("quit", None))
        self.monitor(self.drive(11, "petSD+"), STARTED[0], ("break ea31", PROMPT), *press("select", rb"_xit menu"),
                     *press("prev", rb"\n_djust brightness"), *press("prev", rb"\n_djust LCD contrast"),
                     *press("select", rb"Adjust LCD contrast *\n\["),
                     *press("next", rb"Brightness 255 of 255, contrast 3 of 18"), ("quit", None))

    def test_lcd_controller(self):
        """The firmware finds out which controller the LCD has, it can set the contrast only on an ST7036."""
        for board in "larsp-lcd", "evo2-lcd":
            for controller, contrast in ("0", rb"Contrast: 60 *\n\("), ("1", rb"Contrast: 60 *\n.*contrast 60 of 63.*"):
                with self.subTest(board=board, controller=controller):
                    self.monitor([*self.drive(8, board), "-drive8sd2ieclcd", controller,
                                  "-keybuf", 'open 1,8,15,"xc60":close 1:poke 679,1\n', "-keybuf-delay", "5"],
                                 ("watch store 02a7 if A == $01", PROMPT), ("x", rb"Stop on .*02a7.*" + PROMPT),
                                 ("sd2iec 8", contrast), ("quit", None))

    def test_two_addresses(self):
        """One sd2iec answers as the devices 8 and 10."""
        for name, content in ("A", b"\x15"), ("B", b"\x2a"):
            subprocess.run(["mmd", "-i", self.card, "::/" + name], check=True)
            self.put(self.card, name + "/FILE.PRG", content)
        self.put(self.card, "A/PROGRAM.PRG", self.program(
            "x64sc", 'open 2,8,2,"file*,p,r":get#2,a$:close 2', 'open 2,10,2,"file*,p,r":get#2,b$:close 2',
            "exit asc(a$)+asc(b$)"))
        self.put(self.card, "DRIVES.CFG", b"8:0=//A\r\n10:0=//B\r\n")
        output = self.run_vice("x64sc", *self.drive(8, "larsp"))
        self.assertEqual(output.returncode, 0x15 + 0x2a, output.stdout[-2000:])

    def test_pet(self):
        """A new EEPROM selects the IEEE-488 bus."""
        for board in MENU_BOARDS:
            with self.subTest(board=board):
                self.load("xpet", board, unit=11)

    def test_save_on_each_board(self):
        for board in "larsp", "plus", "sw1", "sw2", *MENU_BOARDS:
            computer, unit = ("xpet", 11) if board in MENU_BOARDS else ("x64sc", 8)
            with self.subTest(board=board):
                self.check(computer, self.drive(unit, board), 'open 1,%d,2,"%s,s,w":print#1,"text":close 1' % (unit, board),
                           "open 1,%d,15:input#1,e:close 1" % unit, "exit %d+e" % PASSED, unit=unit)

    def test_pet_emulation_off(self):
        """The drive releases the bus when the emulation ends in the middle of a byte."""
        self.put(self.card, "FILE.PRG", b"\x55" * 500)
        self.put(self.card, "PROGRAM.PRG", self.program("xpet", 'open 2,11,2,"file*,p,r"', "get#2,a$:poke 634,199:goto 20"))
        self.monitor([*self.drive(11, "petSD+"), "-keybuf", 'load"program*",11\nrun\n', "-keybuf-delay", "5"],
                     ("watch store 027a if A == $c7", PROMPT), ("x", rb"Stop on .*027a.*" + PROMPT), ("delete", PROMPT),
                     ("watch load e820", PROMPT), ("x", rb"Stop on .*e820.*" + PROMPT),
                     ("m e820 e820", rb"e820  (?!ff).*" + PROMPT), ('resourceset "Drive11TrueEmulation" "0"', PROMPT),
                     ("m e820 e820", rb"e820  ff.*" + PROMPT), ("quit", None), computer="xpet")

    def test_cbm2(self):
        for computer in "xcbm2", "xcbm5x0":
            with self.subTest(computer=computer):
                self.check(computer, self.drive(11, "petSD+"), "exit %d" % PASSED, unit=11)

    def test_pet_with_8250(self):
        """A file goes from the disk of an 8250 to the petSD+ and back."""
        content = bytes(range(1, 256)) * 2
        with open(self.path("file"), "wb") as f:
            f.write(content)
        tool("c1541", "-format", "test,01", "d82", self.path("disk.d82"), "-write", self.path("file"), "file,s", check=True)
        options = ["-drive8type", "8250", "-drive8truedrive", "-8", self.path("disk.d82"), *self.drive(11, "petSD+")]
        copy = 'open 2,%d,2,"%s,s,r":open 3,%d,3,"%s,s,w"', "get#2,a$:s=st:print#3,a$;:if s=0 then %d", "close 2:close 3"
        self.check("xpet", options, copy[0] % (8, "file", 11, "copy"), copy[1] % 20, copy[2],
                   copy[0] % (11, "copy", 8, "back"), copy[1] % 50, copy[2], "exit %d" % PASSED, unit=11)
        self.assertEqual(self.get_file(self.card, "copy.S00"), content)
        tool("c1541", self.path("disk.d82"), "-read", "back,s", self.path("back"), check=True)
        with open(self.path("back"), "rb") as f:
            self.assertEqual(f.read(), content)

    def test_pet_board_without_ieee(self):
        output = self.run_vice("xpet", *self.drive(8, "larsp"), cycles=20000000)
        self.assertIn("This board has no IEEE-488 bus", output.stdout)

    def test_board_change(self):
        """Another board starts its own firmware."""
        options = [*self.drive(8, "larsp"), rom_option("evo2-oled"), firmware("evo2-oled")]
        output = self.monitor(options, *STARTED, ("sd2iec 8", rb"No display"), ('resourceset "Drive8SD2IECBoard" "5"', PROMPT),
                              ("delete", PROMPT), ("break e5cd if @ram:$a1 == $01", PROMPT), ("x", KEY),  # 256/60 s after the start
                              ("sd2iec 8", rb"SD2IEC [0-9.]+ "), ("quit", None))[1]
        self.assertIn("board evo2 OLED", output)

    def test_c64_unit_11(self):
        self.load("x64sc", "larsp", unit=11)

    def test_c64_plus_unit_9(self):
        self.load("x64sc", "plus", unit=9)

    def test_c128_larsp(self):
        self.load("x128", "larsp")

    def test_vic20(self):
        self.load("xvic", "larsp")

    def test_plus4(self):
        self.load("xplus4", "larsp")

    def test_c64dtv(self):
        self.load("x64dtv", "larsp")

    def test_supercpu(self):
        self.load("xscpu64", "larsp")

    def test_save(self):
        """The card image on the disk has the data at the end."""
        self.check("x64sc", self.drive(8, "larsp"), 'open 1,8,2,"data,s,w":fori=1to200:print#1,i:next:close 1',
                   "open 1,8,15:input#1,e:close 1", "exit %d+e" % PASSED)
        self.assertEqual(self.get_file(self.card, "data.S00").split(), [b"%d" % i for i in range(1, 201)])

    def test_read_only_card(self):
        self.put(self.card, "PROGRAM.PRG", self.program("x64sc", 'open 1,8,2,"data,s,w":close 1',
                                                        "open 1,8,15:input#1,e:close 1", "exit e"))
        os.chmod(self.card, 0o444)
        output = self.run_vice("x64sc", *self.drive(8, "larsp"))
        self.assertIn("read only", output.stdout)
        self.assertEqual(output.returncode, 26, output.stdout[-2000:])

    def test_with_1541(self):
        """A file goes from the disk of a real 1541 to the sd2iec."""
        with open(self.path("file"), "wb") as f:
            f.write(bytes(range(1, 256)) * 2)
        tool("c1541", "-format", "test,01", "d64", self.path("disk.d64"), "-write", self.path("file"), "file,s", check=True)
        self.check("x64sc", ["-drive9type", "1541", "-drive9truedrive", "-9", self.path("disk.d64"), *self.drive(8, "larsp")],
                   'open 2,9,2,"file,s,r":open 3,8,3,"copy,s,w"', "get#2,a$:s=st:print#3,a$;:if s=0 then 20",
                   "close 2:close 3:exit %d" % PASSED)
        self.assertEqual(self.get_file(self.card, "copy.S00"), bytes(range(1, 256)) * 2)

    def test_two_sd2iec(self):
        other = self.new_card("other.img")
        self.put(other, "FILE.PRG", b"\x2a")
        self.check("x64sc", [*self.drive(8, "larsp"), *self.drive(9, "plus", other)],
                   'open 2,9,2,"file*,p,r":get#2,a$:close 2:exit asc(a$)')

    def test_disk_image(self):
        """The sd2iec opens the D64 on its card, VICE does not see it."""
        self.disk_image("DISK.D64", b"\x2a")
        self.check("x64sc", self.drive(8, "larsp"), 'open 1,8,15,"cd:disk.d64":close 1',
                   'open 2,8,2,"inside,p,r":get#2,a$:close 2:exit asc(a$)')

    def test_fast_loader(self):
        """A loader with two bits at a time reads a file from a D64, this needs the right time on both sides."""
        size = 700
        self.disk_image("DISK.D64", bytes((7 * i + i // 256) & 255 for i in range(size)))
        with open(self.path("disk.d64"), "rb") as f:
            track, sector = f.read()[0x16600 + 3:][:2]      # of the first file in the directory
        tool("/usr/bin/xa", "-o", self.path("loader"), os.path.join(ROOT, "tests", "uload3.asm"), check=True)
        with open(self.path("loader"), "rb") as f:
            code = f.read()
        # the sd2iec knows the loader by the CRC of the drive code, these bytes have the same one
        start = "chr$(54)+chr$(3)"
        program = ["for i=0 to %d:read a:poke 49152+i,a:next" % (len(code) - 1), "poke 2,%d:poke 3,%d" % (track, sector),
                   'open 1,8,15,"cd:disk.d64":input#1,e:if e then exit 1',
                   'print#1,"m-w"%s;chr$(2)chr$(%d)chr$(%d);' % (start, *drive_code(0xdd81)), 'print#1,"m-e"%s;' % start,
                   "sys 49152:if peek(2) or peek(251)+256*peek(252)<>%d then exit 2" % (0x4000 + size),
                   "input#1,e:if e then exit 3", "for i=0 to %d:if peek(16384+i)<>((7*i+int(i/256))and255) then exit 4" % (size - 1),
                   "next:exit %d" % PASSED]
        program += ["data " + ",".join(map(str, code[i:i + 15])) for i in range(0, len(code), 15)]
        for board in "larsp", "plus":
            with self.subTest(board=board):
                self.check("x64sc", self.drive(8, board), *program)

    def test_c128_fast_serial(self):
        """The plus board has the fast bus, larsp has not."""
        self.put(self.card, "LARGE.PRG", b"\x00\x40" + b"\xaa" * 16000)
        cycles = {}
        for board in ("larsp", "plus"):
            output = self.check("x128", self.drive(8, board), 'bload"large*",b0,p16384',
                                "bank 0:p=peek(30000)", "exit %d+(p=170)" % (PASSED + 1))
            cycles[board] = int(re.search(r"cycles elapsed: (\d+)", output.stdout).group(1))
        self.assertLess(cycles["plus"], cycles["larsp"] / 3, cycles)

    def test_eeprom(self):
        """The device number is still changed after VICE has started again, but not the one of another board."""
        options = self.drive(8, "larsp")
        self.check("x64sc", options, 'open 1,8,15,"u0>"+chr$(10):close 1', 'open 1,10,15,"xw":input#1,e:close 1',
                   "exit %d+(e=3)" % (PASSED + 1))
        eeprom = self.path(".local/state/vice/sd2iec-larsp.eeprom")
        self.assertEqual(os.path.getsize(eeprom), 4096)
        self.check("x64sc", options, "exit peek(186)", unit=10, result=10)
        self.check("x64sc", self.drive(8, "evo2"), "exit peek(186)", result=8)
        os.rename(eeprom, self.path("own.bin"))
        self.check("x64sc", options, "exit peek(186)", result=8)
        self.check("x64sc", self.drive(8, "larsp", None, "-eepromsd2ieclarsp", self.path("own.bin")), "exit peek(186)",
                   unit=10, result=10)

    def test_wrong_eeprom_file(self):
        """Another file in place of the EEPROM is not changed, not even by a firmware that writes at its start."""
        contents = {"card.bin": b"\0" * 1000000, "rom.bin": bytes(range(1, 256)) * 17, "short.bin": b"\xff" * 100, "secret.bin": b"\xff" * 4096}
        contents["rom.bin"] = contents["rom.bin"][:4096]
        for name, content in contents.items():
            with open(self.path(name), "wb") as f:
                f.write(content)
        os.chmod(self.path("secret.bin"), 0o200)
        for (computer, board, unit), name in itertools.product((("x64sc", "larsp", 8), ("xpet", "petSD+", 11)), contents):
            with self.subTest(board=board, name=name):
                options = self.drive(unit, board, None, rom_option(board).replace("-dos", "-eeprom"), self.path(name))
                output = self.check(computer, options, 'open 1,%d,15,"xw":input#1,e:close 1' % unit, "exit %d" % PASSED, unit=unit)
                self.assertRegex(output.stdout, name + "(, the| is not the EEPROM)")
                os.chmod(self.path(name), 0o600)
                with open(self.path(name), "rb") as f:
                    self.assertTrue(f.read() == contents[name])
                os.chmod(self.path(name), 0o200 if name == "secret.bin" else 0o600)

    def test_missing_files(self):
        for options, message in ((["-drive8type", "5344"], "Cannot load the firmware sd2iec-larsp.bin of the sd2iec board LarsP"),
                                 (self.drive(8, "larsp", self.path("none.img")), "Cannot open the SD card image"),
                                 (["-drive8type", "5344", "-dossd2iecevo2", firmware("plus"), "-drive8sd2iecboard", "3"],
                                  "is not a firmware for the sd2iec board evo2")):
            with self.subTest(message):
                output = self.run_vice("x64sc", *options, cycles=20000000)
                self.assertIn(message, output.stdout)
                self.assertIn("cycle limit reached", output.stdout)

    def test_problems(self):
        """The monitor shows the same text as the settings, and not any more when the file is right."""
        options = ["-drive8type", "5344", "-drive8sd2ieccard", self.path("none.img"), "-drive8sd2iecboard", "0"]
        self.monitor(options, STARTED[0], ("sd2iec 8", rb"No display.*\nCannot load the firmware sd2iec-larsp.bin of .*" + PROMPT),
                     ('resourceset "DosNameSD2IECLarsP" "%s"' % firmware("larsp"), PROMPT), ("break ea31", PROMPT), ("x", rb"ea31.*" + PROMPT),
                     ("sd2iec 8", rb"No display[^\n]*\nCannot open the SD card image .*none.img.*" + PROMPT),
                     ('resourceset "Drive8SD2IECCard" "%s"' % self.card, PROMPT), ("x", rb"ea31.*" + PROMPT),
                     ("sd2iec 8", rb"No display[^\n]*\n" + PROMPT), ("quit", None))

    def test_problems_snapshot(self):
        """A snapshot has its firmware, and one of a drive without a firmware starts when there is one now."""
        missing = ["-drive8type", "5344", "-drive8sd2ieccard", self.card, "-drive8sd2iecboard", "1"]
        running, stopped = self.path("running.vsf"), self.path("stopped.vsf")
        right = rb"(?s)^(?!.*Cannot load).*SD2IEC.*" + PROMPT
        self.monitor(self.drive(8, "larsp-lcd"), STARTED[0], ('dump "%s"' % running, PROMPT), ("quit", None))
        self.monitor(missing, STARTED[0], ('dump "%s"' % stopped, PROMPT), ("sd2iec 8", rb"Cannot load the firmware.*" + PROMPT),
                     ('undump "%s"' % running, PROMPT), ("sd2iec 8", right), ("quit", None))
        self.monitor(self.drive(8, "larsp-lcd"), STARTED[0], ('undump "%s"' % stopped, PROMPT), ("break ea31", PROMPT),
                     ("ignore 1 $100", PROMPT), ("x", rb"ea31.*" + PROMPT), ("sd2iec 8", right), ("quit", None))

    def test_firmware_crash(self):
        """An empty flash is no program, VICE reports the jam and goes on."""
        with open(self.path("empty.bin"), "wb") as f:
            f.write(b"\xff" * 1024)
        for action in 1, 3, 4:                                  # continue, reset and power cycle do not start it again
            with self.subTest(action=action):
                output = self.run_vice("x64sc", "-drive8type", "5344", "-dossd2ieclarsp",
                                       self.path("empty.bin"), "-jamaction", str(action), cycles=20000000)
                self.assertEqual(output.stdout.count("sd2iec, board"), 1)
                self.assertIn("sd2iec #8: unknown opcode", output.stdout)
                self.assertIn("cycle limit reached", output.stdout)

    def test_second_crash(self):
        """The next firmware can crash too, VICE reports it again."""
        for name in "empty1.bin", "empty2.bin":
            with open(self.path(name), "wb") as f:
                f.write(b"\xff" * 1024)
        output = self.monitor(["-drive8type", "5344", "-dossd2ieclarsp", self.path("empty1.bin"),
                               "-jamaction", "1"], *STARTED,
                              ('resourceset "DosNameSD2IECLarsP" "%s"' % self.path("empty2.bin"), PROMPT),
                              *[("x", KEY)] * 9, ("quit", None))[1]
        self.assertEqual(output.count("sd2iec #8: unknown opcode"), 2, output[-2000:])

    def monitor(self, options, *commands, computer="x64sc"):
        """Send commands to the monitor, each with the answer to wait for. Returns the exit code and the output."""
        with socket.create_server(("127.0.0.1", 0)) as server:
            port = server.getsockname()[1]
        process = subprocess.Popen([os.path.join(BIN, computer), "-default", "-warp", "-debugcart", "-limitcycles",
                                    "200000000", *options, "-remotemonitor", "-remotemonitoraddress",
                                    "ip4://127.0.0.1:%d" % port], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.addCleanup(process.communicate)
        self.addCleanup(process.kill)
        with connect(port) as connection:
            for line, answer in commands:
                connection.sendall(line.encode() + b"\n")
                received = b""
                while answer and not re.search(answer, received, re.DOTALL):
                    try:
                        data = connection.recv(1000)
                    except TimeoutError:
                        connection.sendall(b"\nsc\nr\nsd2iec 8\n")
                        time.sleep(1)
                        self.fail("no answer to %s: %s" % (line, (received + connection.recv(9000)).decode(errors="replace")))
                    self.assertTrue(data, "VICE has ended: %s %s" % (received, data or process.communicate(timeout=20)[0][-1500:]))
                    received += data
            output = process.communicate(timeout=60)[0].decode(errors="replace")
        return process.returncode, output

    def power_ons(self, *commands):
        """How often the firmware starts when the monitor gets the commands after the start."""
        output = self.monitor(self.drive(8, "larsp"), *STARTED, *commands, ("quit", None))[1]
        return output.count("sd2iec, board")

    def load_later(self, computer, options, *commands):
        """Load and run a program after these commands. Returns how often the firmware has started."""
        self.put(self.card, "PROGRAM.PRG", self.program(computer, "exit %d" % PASSED))
        code, output = self.monitor(options, *commands, ('keybuf load"program*",8\\x0drun\\x0d', PROMPT), ("x", None),
                                    computer=computer)
        self.assertEqual(code, PASSED, output[-2000:])
        return output.count("sd2iec, board")

    def test_reset_keeps_running(self):
        self.assertEqual(self.load_later(
            "x64sc", self.drive(8, "larsp"), *STARTED, ("break fce2", PROMPT),
            ("ignore 1 $100000", PROMPT), ("x", KEY),       # the clock of the drive is far from the start
            ("reset 0", rb"Stop on  exec fce2.*" + PROMPT), ("x", KEY), ("delete", PROMPT)), 1)

    def test_change_type(self):
        """The sd2iec starts again after the unit was another drive or none."""
        for other in "1541", "0":
            with self.subTest(other=other):
                self.assertEqual(self.load_later(
                    "x64sc", self.drive(8, "larsp"), *STARTED, ('resourceset "Drive8Type" "%s"' % other, PROMPT),
                    *[("x", KEY)] * 9, ('resourceset "Drive8Type" "5344"', PROMPT), ("delete", PROMPT)), 2)

    def test_after_1571(self):
        """The fast serial bus of a C128 works with the plus board after the unit was a 1571."""
        self.load_later("x128", [*self.drive(8, "plus"), "-drive8type", "1571"], ("until 4d37", rb"exec 4d37.*" + PROMPT),
                        ('resourceset "Drive8Type" "5344"', PROMPT))

    def test_power_cycle(self):
        self.assertEqual(self.power_ons(("reset 1", KEY)), 2)

    def test_display(self):
        for board in "larsp-lcd", "larsp-oled", "evo2-lcd", "evo2-oled":
            with self.subTest(board=board):
                self.monitor(self.drive(8, board), *STARTED, ("sd2iec 8", rb"SD2IEC [0-9.]+ *\nREADY:08"), ("quit", None))

    def test_display_not_connected(self):
        """The firmware for a display works on a board without one."""
        for board in "larsp-lcd", "larsp-oled":
            with self.subTest(board=board):
                options = [*self.drive(8, "larsp"), "-dossd2ieclarsp", firmware(board)]
                self.check("x64sc", options, "exit %d" % PASSED)

    def test_no_display(self):
        self.monitor(self.drive(8, "plus"), *STARTED, ("sd2iec 8", rb"No display"), ("sd2iec 9", rb"Not an sd2iec"),
                     ("quit", None))

    def test_buttons(self):
        """The button changes the disk while a program on the computer waits for it."""
        self.disk_image("DISK1.D64", b"\x2a")
        self.disk_image("DISK2.D64", b"\x2b")
        self.put(self.card, "AUTOSWAP.LST", b"DISK1.D64\r\nDISK2.D64\r\n")
        polled = ("x", rb"Stop on .*02a7.*" + PROMPT)
        for buttons, content in ((["next"], 42), (["next", "next"], 43), (["prev"], 43), (["home"], 42)):
            with self.subTest(buttons=buttons):
                self.put(self.card, "PROGRAM.PRG", self.program(
                    "x64sc", 'open 1,8,15:open 2,8,2,"inside,p,r":a$="":get#2,a$:input#1,e:close 2:close 1',
                    'poke 679,1:if a$<>chr$(%d) then 10' % content, "exit %d" % PASSED))
                presses = [step for button in buttons for step in (("sd2iec 8 " + button, PROMPT), *[polled] * 3)]
                code, output = self.monitor(
                    [*self.drive(8, "larsp"), "-keybuf", 'load"program*",8\nrun\n', "-keybuf-delay", "5"],
                    ("watch store 02a7 if A == $01", PROMPT), polled, *presses[:-1], ("delete", PROMPT), ("x", None))
                self.assertEqual(code, PASSED, output[-2000:])

    def test_rom_set(self):
        """A ROM set adds its own directory to the search path only while it is loaded."""
        os.mkdir(self.path("DRIVES"))
        with open(firmware("plus"), "rb") as source, open(self.path("DRIVES/own.bin"), "wb") as copy:
            copy.write(source.read())
        output = self.monitor(self.drive(8, "larsp"), *STARTED, ('resourceset "Directory" "%s"' % self.directory, PROMPT),
                              ('resourceset "DosNameSD2IECPlus" "own.bin"', PROMPT), ('resourceset "Directory" "$$"', PROMPT),
                              ('resourceset "Drive8SD2IECBoard" "6"', PROMPT), *[("x", KEY)] * 9, ("quit", None))[1]
        self.assertIn("sd2iec, board sd2iec-plus", output)

    def test_snapshot(self):
        """A program reads a file, the snapshot from the middle of it continues with the same byte."""
        data = bytes(range(256)) + bytes(range(244))
        self.put(self.card, "FILE.PRG", data)
        self.put(self.card, "PROGRAM.PRG", self.program(
            "x64sc", 'open 2,8,2,"file*,p,r":n=0', 'get#2,a$:s=st:a=asc(a$+chr$(0)):if a<>(n and 255) then poke 680,1:end',
            "n=n+1:if n=200 then poke 679,1", "if s=0 then 20", "poke 680,1-41*(n=500)"))
        snapshot = self.path("snapshot.vsf")
        self.monitor([*self.drive(8, "plus"), "-keybuf", 'load"program*",8\nrun\n', "-keybuf-delay", "5"],
                     ("watch store 02a7 if A == $01", PROMPT), ("x", rb"Stop on .*02a7.*" + PROMPT),
                     ('dump "%s"' % snapshot, PROMPT), ("quit", None))
        # the firmware comes from the snapshot, the debug cartridge does not work after it
        self.monitor(["-drive8sd2ieccard", self.card], *STARTED[:1], ('undump "%s"' % snapshot, PROMPT),
                     ('resourceget "Drive8SD2IECBoard"', rb"6.*" + PROMPT),
                     ("watch store 02a8", PROMPT), ("x", rb"Stop on .*02a8.*A:2A.*" + PROMPT), ("quit", None))

    def test_pet_snapshot(self):
        """The same on the IEEE-488 bus, the file is open and the drive talks."""
        self.put(self.card, "FILE.PRG", bytes(range(256)) * 2)
        self.put(self.card, "PROGRAM.PRG", self.program(
            "xpet", 'open 2,11,2,"file*,p,r":n=0', 'get#2,a$:s=st:a=asc(a$+chr$(0)):if a<>(n and 255) then poke 635,1:end',
            "n=n+1:if n=200 then poke 634,199", "if s=0 then 20", "poke 635,1-41*(n=512)"))
        snapshot = self.path("snapshot.vsf")
        self.monitor([*self.drive(11, "petSD+"), "-keybuf", 'load"program*",11\nrun\n', "-keybuf-delay", "5"],
                     ("watch store 027a if A == $c7", PROMPT), ("x", rb"Stop on .*027a.*" + PROMPT),
                     ('dump "%s"' % snapshot, PROMPT), ("quit", None), computer="xpet")
        self.monitor(["-drive11sd2ieccard", self.card], ('undump "%s"' % snapshot, PROMPT),
                     ("watch store 027b", PROMPT), ("x", rb"Stop on .*027b.*A:2A.*" + PROMPT), ("quit", None), computer="xpet")

    def test_snapshot_with_roms(self):
        """The interfaces save the ROMs too, only the binary monitor can do it without a window."""
        with socket.create_server(("127.0.0.1", 0)) as server:
            port = server.getsockname()[1]
        snapshot = self.path("snapshot.vsf").encode()
        body = bytes([1, 0, len(snapshot)]) + snapshot
        process = subprocess.Popen([os.path.join(BIN, "x64sc"), "-default", "-warp", "-limitcycles", "200000000",
                                    *self.drive(8, "larsp"), "-binarymonitor", "-binarymonitoraddress",
                                    "ip4://127.0.0.1:%d" % port], stdout=subprocess.DEVNULL)
        self.addCleanup(process.communicate)
        self.addCleanup(process.kill)
        with connect(port) as connection, connection.makefile("rb") as answers:
            connection.sendall(struct.pack("<BBIIB", 2, 2, len(body), 1, 0x41) + body)
            request = None
            while request != 1:                                 # others tell that the computer has stopped
                _, _, length, _, error, request = struct.unpack("<BBIBBI", answers.read(12))
                answers.read(length)
        self.assertEqual(error, 0)
        self.monitor(["-drive8sd2ieccard", self.card], *STARTED[:1], ('undump "%s"' % self.path("snapshot.vsf"), PROMPT),
                     ('resourceget "Drive8Type"', rb"5344.*" + PROMPT), ("quit", None))

    def test_monitor_lines_together(self):
        """The monitor answers two lines that arrive at once, also when the first one starts the computer."""
        self.monitor(self.drive(8, "larsp"), *STARTED, ("sd2iec 9\nsd2iec 9", rb"Not an sd2iec.*Not an sd2iec.*" + PROMPT),
                     ("x\nsd2iec 9", rb"Not an sd2iec.*" + PROMPT), ("quit", None))

    def test_drive_reset(self):
        self.assertEqual(self.power_ons(("reset 8", PROMPT), ("x", KEY)), 2)


if __name__ == "__main__":
    unittest.main()
