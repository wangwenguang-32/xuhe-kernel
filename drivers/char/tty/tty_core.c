#include <tty.h>
#include <vga.h>
#include <char_device.h>
#include <irqflags.h>

#define NEXT_RECORD(index) (((index) + 1U) % TTY_QUEUE_SIZE)

static tty_t terminals[TTY_COUNT];
static int initialized;

static int control_matches(tty_t *terminal, uint32_t index, uint8_t c)
{
	return terminal->termios.c_cc[index] &&
	       terminal->termios.c_cc[index] == c;
}

/* All private editing and queue helpers require IRQ exclusion. */
static void flush_input(tty_t *terminal)
{
	/* Preserve wait-head linkage; IO is currently nonblocking. */
	terminal->read.head = terminal->read.tail = 0;
	terminal->read.data = 0;
	terminal->edit_length = 0;
	terminal->record_head = terminal->record_tail = 0;
	terminal->literal_next = 0;
}

static void discard_output(tty_t *terminal)
{
	terminal->write.head = terminal->write.tail = 0;
	terminal->write.data = 0;
	if (terminal->operation.column)
		terminal->output_column = terminal->operation.column(terminal);
}

void tty_flush_output(tty_t *terminal)
{
	uint32_t flags = local_irq_save();

	if (terminal && !terminal->output_stopped &&
	    terminal->operation.write) {
		terminal->operation.write(terminal);
		if (terminal->operation.column)
			terminal->output_column =
				terminal->operation.column(terminal);
	}
	local_irq_restore(flags);
}

/* Called with IRQs disabled. Reserve a complete expansion before enqueuing. */
static int emit_output(tty_t *terminal, uint8_t c)
{
	uint8_t bytes[8];
	uint32_t length = 1, i, free;
	uint32_t oflag = terminal->termios.c_oflag;
	int mapped_cr = 0;

	/* Direct kernel console output may have moved the hardware cursor. */
	if (!tty_queue_count(&terminal->write) && terminal->operation.column)
		terminal->output_column = terminal->operation.column(terminal);
	bytes[0] = c;
	if (oflag & OPOST) {
		if ((oflag & OLCUC) && c >= 'a' && c <= 'z')
			c -= 'a' - 'A';
		if (c == '\r') {
			if ((oflag & ONOCR) && !terminal->output_column)
				return 0;
			if (oflag & OCRNL) {
				c = '\n';
				mapped_cr = 1;
			}
		}
		bytes[0] = c;
		if (c == '\n' && (oflag & ONLCR) && !mapped_cr) {
			bytes[0] = '\r';
			bytes[1] = '\n';
			length = 2;
		} else if (c == '\t' && (oflag & TABDLY) == XTABS) {
			length = 8 - (terminal->output_column & 7);
			for (i = 0; i < length; i++)
				bytes[i] = ' ';
		}
	}
	free = TTY_QUEUE_SIZE - 1 - tty_queue_count(&terminal->write);
	if (free < length) {
		tty_flush_output(terminal);
		free = TTY_QUEUE_SIZE - 1 - tty_queue_count(&terminal->write);
	}
	if (free < length)
		return 1;
	for (i = 0; i < length; i++) {
		enqueue_tail(&terminal->write, bytes[i]);
		if (bytes[i] == '\r')
			terminal->output_column = 0;
		else if (bytes[i] == '\b') {
			if (terminal->output_column)
				terminal->output_column--;
		} else if (bytes[i] == '\t')
			terminal->output_column +=
				8 - (terminal->output_column & 7);
		else if (bytes[i] >= 32 && bytes[i] != 127)
			terminal->output_column++;
	}
	tty_flush_output(terminal);
	return 0;
}

int32_t tty_write(tty_t *terminal, const void *buffer, uint32_t count)
{
	uint32_t flags, copied = 0;

	if (!terminal || (!buffer && count) || count > 0x7fffffffU)
		return CHAR_ERR_INVALID;
	if (!count)
		return 0;
	flags = local_irq_save();
	if (!terminal->operation.write) {
		local_irq_restore(flags);
		return CHAR_ERR_UNSUPPORTED;
	}
	if (terminal->termios.c_lflag & FLUSHO) {
		local_irq_restore(flags);
		return count;
	}
	while (copied < count) {
		if (emit_output(terminal, ((const uint8_t *)buffer)[copied]))
			break;
		copied++;
	}
	local_irq_restore(flags);
	return copied ? (int32_t)copied : CHAR_ERR_AGAIN;
}

/* Width is used only to erase the current, uncommitted input line. */
static uint32_t echo_character(tty_t *terminal, uint8_t c)
{
	uint32_t width;

	if (!(terminal->termios.c_lflag & ECHO)) {
		if (c == '\n' && (terminal->termios.c_lflag & ECHONL))
			emit_output(terminal, c);
		return 0;
	}
	if ((terminal->termios.c_lflag & ECHOCTL) &&
	    ((c < 32 && c != '\n' && c != '\t') || c == 127)) {
		if (emit_output(terminal, '^'))
			return 0;
		return emit_output(terminal, c == 127 ? '?' : c + '@') ? 1 : 2;
	}
	width = c == '\t' ? 8 - (terminal->output_column & 7) : 1;
	return emit_output(terminal, c) ? 0 : width;
}

static uint32_t echo_edit_character(tty_t *terminal, uint8_t c)
{
	/* A newline stored in the edit buffer was quoted, not a delimiter. */
	if (c == '\n' && (terminal->termios.c_lflag & (ECHO | ECHOCTL)) ==
	    (ECHO | ECHOCTL)) {
		if (emit_output(terminal, '^'))
			return 0;
		return emit_output(terminal, 'J') ? 1 : 2;
	}
	return echo_character(terminal, c);
}

static void erase_character(tty_t *terminal)
{
	uint32_t width;

	if (!terminal->edit_length)
		return;
	width = terminal->echo_width[--terminal->edit_length];
	if (!(terminal->termios.c_lflag & ECHO))
		return;
	if (terminal->termios.c_lflag & ECHOE) {
		while (width--) {
			emit_output(terminal, '\b');
			emit_output(terminal, ' ');
			emit_output(terminal, '\b');
		}
	} else {
		echo_character(terminal, terminal->termios.c_cc[VERASE]);
	}
}

static void kill_line(tty_t *terminal)
{
	if ((terminal->termios.c_lflag & (ECHO | ECHOE | ECHOKE)) ==
	    (ECHO | ECHOE | ECHOKE)) {
		while (terminal->edit_length)
			erase_character(terminal);
	} else {
		terminal->edit_length = 0;
		if (terminal->termios.c_lflag & ECHO) {
			echo_character(terminal, terminal->termios.c_cc[VKILL]);
			if (terminal->termios.c_lflag & ECHOK)
				emit_output(terminal, '\n');
		}
	}
}

static int word_space(uint8_t c)
{
	return c == ' ' || c == '\t';
}

static void erase_word(tty_t *terminal)
{
	while (terminal->edit_length &&
	       word_space(terminal->edit[terminal->edit_length - 1]))
		erase_character(terminal);
	while (terminal->edit_length &&
	       !word_space(terminal->edit[terminal->edit_length - 1]))
		erase_character(terminal);
}

static void reprint_line(tty_t *terminal)
{
	uint32_t i;

	if (!(terminal->termios.c_lflag & ECHO))
		return;
	emit_output(terminal, '\n');
	for (i = 0; i < terminal->edit_length; i++)
		terminal->echo_width[i] =
			echo_edit_character(terminal, terminal->edit[i]);
}

static int commit_line(tty_t *terminal, int delimiter, uint8_t c)
{
	uint32_t i, length = terminal->edit_length + (delimiter ? 1 : 0);

	if (NEXT_RECORD(terminal->record_tail) == terminal->record_head ||
	    length > TTY_QUEUE_SIZE - 1 - tty_queue_count(&terminal->read))
		return 1;
	for (i = 0; i < terminal->edit_length; i++)
		enqueue_tail(&terminal->read, terminal->edit[i]);
	if (delimiter)
		enqueue_tail(&terminal->read, c);
	terminal->records[terminal->record_tail] = length;
	terminal->record_tail = NEXT_RECORD(terminal->record_tail);
	terminal->edit_length = 0;
	return 0;
}

static void record_signal(tty_t *terminal, uint32_t event, uint8_t c)
{
	if (!(terminal->termios.c_lflag & NOFLSH)) {
		flush_input(terminal);
		discard_output(terminal);
	}
	terminal->signal_events |= event;
	if (terminal->termios.c_lflag & ECHO) {
		echo_character(terminal, c);
		emit_output(terminal, '\n');
	}
}

void tty_handle_char(tty_t *terminal, int8_t value)
{
	uint32_t flags, i;
	uint8_t c = (uint8_t)value;
	int literal;

	if (!terminal)
		return;
	flags = local_irq_save();
	if (terminal->termios.c_iflag & ISTRIP)
		c &= 0x7f;
	literal = terminal->literal_next;
	terminal->literal_next = 0;
	if (!literal) {
		if (c == '\r') {
			if (terminal->termios.c_iflag & IGNCR)
				goto out;
			if (terminal->termios.c_iflag & ICRNL)
				c = '\n';
		} else if (c == '\n' && (terminal->termios.c_iflag & INLCR))
			c = '\r';
		if ((terminal->termios.c_iflag & IUCLC) && c >= 'A' && c <= 'Z')
			c += 'a' - 'A';
		if (terminal->termios.c_iflag & IXON) {
			if (control_matches(terminal, VSTART, c)) {
				terminal->output_stopped = 0;
				tty_flush_output(terminal);
				goto out;
			}
			if (control_matches(terminal, VSTOP, c)) {
				terminal->output_stopped = 1;
				goto out;
			}
			if (terminal->output_stopped &&
			    (terminal->termios.c_iflag & IXANY)) {
				terminal->output_stopped = 0;
				tty_flush_output(terminal);
			}
		}
		if (terminal->termios.c_lflag & ISIG) {
			if (control_matches(terminal, VINTR, c)) {
				record_signal(terminal,
					      TTY_SIGNAL_INTERRUPT, c);
				goto out;
			}
			if (control_matches(terminal, VQUIT, c)) {
				record_signal(terminal, TTY_SIGNAL_QUIT, c);
				goto out;
			}
			if (control_matches(terminal, VSUSP, c)) {
				record_signal(terminal, TTY_SIGNAL_SUSPEND, c);
				goto out;
			}
		}
	}
	if (!(terminal->termios.c_lflag & ICANON)) {
		if (enqueue_tail(&terminal->read, c))
			terminal->dropped_input++;
		else
			echo_character(terminal, c);
		goto out;
	}
	if (!literal) {
		if (control_matches(terminal, VERASE, c)) {
			erase_character(terminal);
			goto out;
		}
		if (control_matches(terminal, VKILL, c)) {
			kill_line(terminal);
			goto out;
		}
		if (control_matches(terminal, VEOF, c)) {
			if (commit_line(terminal, 0, 0))
				terminal->dropped_input++;
			goto out;
		}
		if (terminal->termios.c_lflag & IEXTEN) {
			if (control_matches(terminal, VLNEXT, c)) {
				terminal->literal_next = 1;
				goto out;
			}
			if (control_matches(terminal, VWERASE, c)) {
				erase_word(terminal);
				goto out;
			}
			if (control_matches(terminal, VREPRINT, c)) {
				reprint_line(terminal);
				goto out;
			}
			if (control_matches(terminal, VDISCARD, c)) {
				terminal->termios.c_lflag ^= FLUSHO;
				if (terminal->termios.c_lflag & FLUSHO)
					discard_output(terminal);
				goto out;
			}
		}
		if (c == '\n' || control_matches(terminal, VEOL, c) ||
		    control_matches(terminal, VEOL2, c)) {
			if (commit_line(terminal, 1, c))
				terminal->dropped_input++;
			else
				echo_character(terminal, c);
			goto out;
		}
	}
	/* Leave one slot for a delimiter; overlong lines stay editable. */
	if (terminal->edit_length == TTY_QUEUE_SIZE - 2) {
		terminal->dropped_input++;
		goto out;
	}
	i = terminal->edit_length++;
	terminal->edit[i] = c;
	terminal->echo_width[i] = echo_edit_character(terminal, c);
out:
	local_irq_restore(flags);
}

int32_t tty_read(tty_t *terminal, void *buffer, uint32_t count)
{
	uint32_t flags, copied = 0, available, minimum;
	int8_t c;

	if (!terminal || (!buffer && count) || count > 0x7fffffffU)
		return CHAR_ERR_INVALID;
	if (!count)
		return 0;
	flags = local_irq_save();
	if (terminal->termios.c_lflag & ICANON) {
		if (terminal->record_head == terminal->record_tail) {
			local_irq_restore(flags);
			return CHAR_ERR_AGAIN;
		}
		available = terminal->records[terminal->record_head];
		if (available > tty_queue_count(&terminal->read)) {
			local_irq_restore(flags);
			return CHAR_ERR_INVALID;
		}
		if (count > available)
			count = available;
		while (copied < count && !dequeue_head(&terminal->read, &c))
			((uint8_t *)buffer)[copied++] = (uint8_t)c;
		terminal->records[terminal->record_head] -= copied;
		if (!terminal->records[terminal->record_head])
			terminal->record_head =
				NEXT_RECORD(terminal->record_head);
		local_irq_restore(flags);
		return copied;
	}
	while (copied < count && !dequeue_head(&terminal->read, &c))
		((uint8_t *)buffer)[copied++] = (uint8_t)c;
	minimum = terminal->termios.c_cc[VMIN];
	local_irq_restore(flags);
	return copied || !minimum ? (int32_t)copied : CHAR_ERR_AGAIN;
}

uint32_t tty_take_signals(tty_t *terminal)
{
	uint32_t flags = local_irq_save(), events = 0;

	if (terminal) {
		events = terminal->signal_events;
		terminal->signal_events = 0;
	}
	local_irq_restore(flags);
	return events;
}

int tty_get_termios(tty_t *terminal, termios_t *attributes)
{
	uint32_t flags, i;

	if (!terminal || !attributes)
		return CHAR_ERR_INVALID;
	flags = local_irq_save();
	attributes->c_iflag = terminal->termios.c_iflag;
	attributes->c_oflag = terminal->termios.c_oflag;
	attributes->c_cflag = terminal->termios.c_cflag;
	attributes->c_lflag = terminal->termios.c_lflag;
	attributes->c_line = terminal->termios.c_line;
	for (i = 0; i < NCCS; i++)
		attributes->c_cc[i] = terminal->termios.c_cc[i];
	local_irq_restore(flags);
	return 0;
}

int tty_set_termios(tty_t *terminal, const termios_t *attributes, int flush)
{
	uint32_t flags, i;
	uint32_t iflags = ISTRIP | INLCR | IGNCR | ICRNL | IUCLC | IXON | IXANY;
	uint32_t oflags = OPOST | OLCUC | ONLCR | OCRNL | ONOCR | TABDLY;
	uint32_t lflags = ISIG | ICANON | ECHO | ECHOE | ECHOK | ECHONL |
			 NOFLSH | ECHOCTL | ECHOKE | IEXTEN | FLUSHO;

	if (!terminal || !attributes)
		return CHAR_ERR_INVALID;
	if (attributes->c_line || (attributes->c_iflag & ~iflags) ||
	    (attributes->c_oflag & ~oflags) ||
	    (attributes->c_lflag & ~lflags) ||
	    (attributes->c_cflag & ~(CS8 | CREAD | CLOCAL)) ||
	    ((attributes->c_cflag & CSIZE) &&
	     (attributes->c_cflag & CSIZE) != CS8) ||
	    ((attributes->c_oflag & TABDLY) &&
	     (attributes->c_oflag & TABDLY) != XTABS) ||
	    attributes->c_cc[VTIME] || attributes->c_cc[VMIN] > 1)
		return CHAR_ERR_UNSUPPORTED;
	flags = local_irq_save();
	if (!flush &&
	    ((attributes->c_lflag ^ terminal->termios.c_lflag) & ICANON) &&
	    (terminal->edit_length ||
	     terminal->record_head != terminal->record_tail ||
	     !EMPTY(&terminal->read))) {
		local_irq_restore(flags);
		return CHAR_ERR_AGAIN;
	}
	if (flush)
		flush_input(terminal);
	if ((attributes->c_lflag ^ terminal->termios.c_lflag) & ICANON)
		terminal->literal_next = 0;
	terminal->termios.c_iflag = attributes->c_iflag;
	terminal->termios.c_oflag = attributes->c_oflag;
	terminal->termios.c_cflag = attributes->c_cflag;
	terminal->termios.c_lflag = attributes->c_lflag;
	terminal->termios.c_line = attributes->c_line;
	for (i = 0; i < NCCS; i++)
		terminal->termios.c_cc[i] = attributes->c_cc[i];
	if (!(attributes->c_iflag & IXON)) {
		terminal->output_stopped = 0;
		tty_flush_output(terminal);
	}
	local_irq_restore(flags);
	return 0;
}

tty_t *tty_get(uint32_t index)
{
	return initialized && index < TTY_COUNT ? &terminals[index] : 0;
}

tty_t *tty_active(void)
{
	return tty_get(vga_console_active());
}

int tty_switch(uint32_t index)
{
	if (!initialized || index >= TTY_COUNT)
		return -1;
	return vga_console_switch(index);
}

void tty_init(void)
{
	uint32_t i, j;

	if (initialized)
		return;
	vga_console_init();
	for (i = 0; i < TTY_COUNT; i++) {
		tty_t *terminal = &terminals[i];

		terminal->console_index = i;
		tty_queue_init(&terminal->read);
		tty_queue_init(&terminal->write);
		terminal->operation.write = vga_write;
		terminal->operation.column = vga_terminal_column;
		terminal->output_column = vga_terminal_column(terminal);
		terminal->termios.c_iflag = ICRNL | IXON;
		terminal->termios.c_oflag = OPOST | ONLCR;
		terminal->termios.c_cflag = CS8 | CREAD | CLOCAL;
		terminal->termios.c_lflag = ISIG | ICANON | ECHO | ECHOE |
					   ECHOK | ECHOCTL | ECHOKE | IEXTEN;
		terminal->termios.c_line = 0;
		for (j = 0; j < NCCS; j++)
			terminal->termios.c_cc[j] = 0;
		terminal->termios.c_cc[VINTR] = 3;
		terminal->termios.c_cc[VQUIT] = 28;
		terminal->termios.c_cc[VERASE] = 127;
		terminal->termios.c_cc[VKILL] = 21;
		terminal->termios.c_cc[VEOF] = 4;
		terminal->termios.c_cc[VMIN] = 1;
		terminal->termios.c_cc[VSTART] = 17;
		terminal->termios.c_cc[VSTOP] = 19;
		terminal->termios.c_cc[VSUSP] = 26;
		terminal->termios.c_cc[VREPRINT] = 18;
		terminal->termios.c_cc[VDISCARD] = 15;
		terminal->termios.c_cc[VWERASE] = 23;
		terminal->termios.c_cc[VLNEXT] = 22;
	}
	initialized = 1;
}
