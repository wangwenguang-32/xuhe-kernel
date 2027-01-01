# Fixed virtual terminals

`tty_register_driver()` reserves `TTY_COUNT + 1` character device numbers
and registers the shared driver. Each of the six static tty_t objects has independent read/write
queues, termios defaults and a console index. `tty_init()` initializes them once
and preserves the boot display and queued input if called again.
`tty_register_device()` then publishes tty1 through tty6 and tty0 using
one driver descriptor, one operations table and a separate cdev.private_data
pointer per interface. char_publish registers the owner and links its character
interface. The character layer assigns device IDs independently of terminal numbers.

- Alt+F1 through Alt+F6 selects the displayed terminal and keyboard destination.
- /dev/tty1 through /dev/tty6 always access their corresponding fixed terminal.
- /dev/tty0 is a compatibility/current-terminal alias, resolved once at the
  beginning of each read/write operation. An already open tty0 handle follows
  later switches; a fixed ttyN handle does not.
- Every terminal has independent 80x25 VGA cells, cursor and minimal CSI parser
  state. Inactive output updates its buffer; switching redraws it and restores
  the cursor. Supported CSI includes H/f, A/B/C/D, J (0/2) and K (0/2). This is
  not a full ANSI terminal emulator.
- Kernel printf and the direct user console syscall follow the active terminal
  per character. Their output is stored in the same screen buffer and survives
  switching. Startup begins on tty1; other terminals initially have blank screens.
- Key input is routed to the active TTY. Line buffering and echo remain per TTY;
  unsupported E0 navigation codes are ignored instead of entering keypad digits.

These are terminal endpoints, not six automatically started shells. init still
runs its existing demonstration. Switching to a blank terminal permits keyboard
echo; launching separate shells requires additional user-program startup and
per-process descriptor setup. Sessions, controlling terminals, job control,
blocking input wakeups, PTYs, serial TTYs and SMP are not implemented here.

UP IRQ exclusion protects rendering, switch operations and character IO.
Registered objects live permanently; there is no unregister or terminal free.
The VGA backend initializes its static screen buffers on first early output,
so normal boot printf remains available before the TTY driver is initialized.

## Line discipline

tty_core.c owns input editing, completed input records, termios processing and
output flow control. tty_char_device.c resolves the device's tty_t and delegates
to tty_read/tty_write. VGA only renders the processed output bytes. All state is
per terminal and remains independent when switching screens.

Canonical input is kept in an edit buffer until newline, VEOL/VEOL2 or VEOF.
Only committed records enter the readable queue. A read consumes at most one
record, supports partial reads, and leaves the remainder available. VEOF with a
pending line commits it without adding the EOF byte; VEOF on an empty line
produces one zero-length read. EOF does not permanently close a terminal.

Default editing and controls:

- Backspace (DEL) removes the last uncommitted byte. Ctrl+U kills the pending
  line and Ctrl+W erases the previous whitespace-delimited word. Previously
  committed lines remain intact.
- Ctrl+V quotes the next input byte; Ctrl+R reprints the pending line if ECHO is
  enabled. Editing is byte-based; UTF-8 grapheme editing is not implemented.
- Ctrl+C, Ctrl+backslash and Ctrl+Z record interrupt, quit and suspend event bits.
  Unless NOFLSH is set they also discard queued input/output. tty_take_signals
  consumes these bits; they are not POSIX signal numbers and no foreground
  process group receives them yet.
- Ctrl+S pauses terminal output and Ctrl+Q resumes it. The write queue is finite;
  queued bytes drain on resume. IXANY optionally resumes on another input byte.
- Ctrl+O toggles FLUSHO, dropping queued output when enabled; application writes
  are accepted and discarded until output is enabled again.

Supported input processing includes ISTRIP, IGNCR/ICRNL/INLCR and IUCLC. Echo
supports ECHO/ECHOE/ECHOK/ECHONL/ECHOCTL/ECHOKE. Output processing supports OPOST,
ONLCR, OCRNL, ONOCR, OLCUC and XTABS. With OPOST disabled, newline does not imply
carriage return in the VGA backend. Direct kernel console output keeps its own
newline-to-CRLF behavior for boot logging.

Both tty_read and tty_write take kernel-accessible buffers and return byte
counts, or character-device errors. Reads with no complete canonical record
return CHAR_ERR_AGAIN. Raw input delivers bytes immediately; an empty read
returns CHAR_ERR_AGAIN with VMIN=1 or zero with VMIN=0. Zero-length IO returns
zero. Writes may be partial if output is paused and the queue fills. Expanded
output, such as CRLF or spaces for one tab, is reserved as a complete unit.

Each ring has 1023 usable slots. The pending canonical line is limited to 1022
bytes, reserving room for its delimiter. Excess input increments dropped_input.
If a complete line cannot be committed because the read/record queue is full,
the pending text stays editable; a delimiter can be retried after reading.

Kernel callers can use tty_get_termios/tty_set_termios. Passing flush=1 discards
pending input. Changing ICANON while input is pending otherwise returns
CHAR_ERR_AGAIN rather than silently reinterpreting queued records. Unsupported
flags, VMIN greater than 1 and nonzero VTIME return CHAR_ERR_UNSUPPORTED without
changing attributes. These helpers are not yet exposed through a user ioctl.
Blocking reads, timed reads, wait-queue wakeups, process-group signal delivery,
controlling-terminal ownership and full POSIX terminal semantics need further
scheduler and syscall integration.

## Verification

Host-side regression tests, without a compiler or hardware IO:

    python drivers/char/tty/test_line_discipline.py
    python drivers/char/tty/test_terminals.py

The tests interpret actual C functions with simulated backend IO, video memory
and keyboard events. They exercise the actual C queue and line-discipline
algorithms: line commits, partial reads, EOF, editing, quoting, echo controls,
raw bytes, attribute changes, signal events, flow control and full queues. They
also check isolated screens/cursors, background output, redraw, scroll/CSI,
fixed-device routing, tty0 alias semantics, repeat initialization/registration,
Alt+F-key switching and ASCII Ctrl keys. They do not compile or type-check the
kernel and do not replace guest hardware validation. No kernel build or QEMU
execution was performed.

Guest checks after updating the kernel image:

1. Confirm the startup tty1..tty6 message and existing init output on tty1.
2. Press Alt+F2, type a line, then Alt+F1 and return: screens remain independent.
3. Repeat on all six terminals; cursor/input state should be preserved.
4. Open /dev/tty2 and write while tty1 is visible; view the text with Alt+F2.
5. Open two different ttyN devices, enter lines on each, and verify reads do not
   consume the other terminal's input.
6. Check Backspace, Ctrl+U/Ctrl+W, Ctrl+V and Ctrl+R. Enter a partial line followed
   by Ctrl+D; verify its bytes can be read without a newline. Ctrl+D on an empty
   line should cause one zero-length read.
7. Press Ctrl+S, write to that ttyN, then Ctrl+Q; queued output should appear.
   Other terminals should remain usable during the pause.

For a kernel-side background-output check after driver initialization:

    char_device_t *device = char_device_find("tty2");
    if (device)
        char_write_device(device, "Hello tty2\n", 11);
