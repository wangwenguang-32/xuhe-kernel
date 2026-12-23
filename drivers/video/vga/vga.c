#include <vga.h>
#include <io.h>
#include <irqflags.h>

#define CRTC_INDEX 0x3d4
#define CRTC_DATA 0x3d5
uint32_t xpos, ypos;
volatile uint8_t *video = (volatile uint8_t *)VIDEO;

static uint8_t crtc_read(uint8_t index)
{
	outb(CRTC_INDEX, index);
	return inb(CRTC_DATA);
}
static void crtc_write(uint8_t index, uint8_t value)
{
	outb(CRTC_INDEX, index);
	outb(CRTC_DATA, value);
}

void cursor_set_pos(uint8_t row, uint8_t col)
{
	uint32_t flags = local_irq_save();
	uint16_t position;
	if (row >= LINES)
		row = LINES - 1;
	if (col >= COLUMNS)
		col = COLUMNS - 1;
	position = row * COLUMNS + col;
	crtc_write(CURSOR_POS_LOW, position & 255);
	crtc_write(CURSOR_POS_HIGH, position >> 8);
	local_irq_restore(flags);
}

void cursor_get_pos(uint8_t *row, uint8_t *col)
{
	uint32_t flags = local_irq_save();
	uint16_t position = crtc_read(CURSOR_POS_LOW);
	position |= (uint16_t)crtc_read(CURSOR_POS_HIGH) << 8;
	if (row)
		*row = position / COLUMNS;
	if (col)
		*col = position % COLUMNS;
	local_irq_restore(flags);
}

void cursor_enable(void)
{
	uint32_t flags = local_irq_save();
	uint8_t last_scanline = crtc_read(0x09) & 0x1f;
	uint8_t start = last_scanline ? last_scanline - 1 : 0;
	/* Clear cursor-disable bit; preserve unrelated CRTC control bits. */
	crtc_write(0x0a, (crtc_read(0x0a) & 0xc0) | start);
	crtc_write(0x0b, (crtc_read(0x0b) & 0xe0) | last_scanline);
	cursor_set_pos(ypos, xpos);
	local_irq_restore(flags);
}

struct text_console {
	uint16_t cells[LINES * COLUMNS];
	uint32_t x, y;
	uint32_t escape, parameter, parameters[2];
	uint8_t attribute;
};

static struct text_console consoles[TTY_COUNT];
static uint32_t active_console;
static int consoles_ready;

static void present(void)
{
	volatile uint16_t *cells = (void *)video;
	struct text_console *console = &consoles[active_console];
	uint32_t i;

	for (i = 0; i < LINES * COLUMNS; i++)
		cells[i] = console->cells[i];
	xpos = console->x;
	ypos = console->y;
	cursor_set_pos(ypos, xpos);
}

void vga_console_init(void)
{
	uint32_t flags = local_irq_save(), i, j;

	if (!consoles_ready) {
		for (i = 0; i < TTY_COUNT; i++) {
			struct text_console *console = &consoles[i];

			console->x = console->y = 0;
			console->escape = console->parameter = 0;
			console->parameters[0] = console->parameters[1] = 0;
			console->attribute = ATTRIBUTE;
			for (j = 0; j < LINES * COLUMNS; j++)
				console->cells[j] = (ATTRIBUTE << 8) | ' ';
		}
		active_console = 0;
		consoles_ready = 1;
		present();
		cursor_enable();
	}
	local_irq_restore(flags);
}

uint32_t vga_console_active(void)
{
	return active_console;
}

int vga_console_switch(uint32_t index)
{
	uint32_t flags;

	if (index >= TTY_COUNT)
		return -1;
	flags = local_irq_save();
	vga_console_init();
	active_console = index;
	present();
	local_irq_restore(flags);
	return 0;
}

static void scroll_console(struct text_console *console)
{
	uint32_t i;

	for (i = 0; i < (LINES - 1) * COLUMNS; i++)
		console->cells[i] = console->cells[i + COLUMNS];
	for (; i < LINES * COLUMNS; i++)
		console->cells[i] = (console->attribute << 8) | ' ';
}

static void erase_cells(struct text_console *console, uint32_t first,
			 uint32_t limit)
{
	while (first < limit)
		console->cells[first++] = (console->attribute << 8) | ' ';
}

/* Minimal CSI support used by the existing TTY control handlers. */
static void csi_command(struct text_console *console, uint8_t c)
{
	uint32_t first = console->parameters[0];
	uint32_t second = console->parameters[1];

	switch (c) {
	case 'H':
	case 'f':
		console->y = first ? first - 1 : 0;
		console->x = second ? second - 1 : 0;
		break;
	case 'A':
		first = first ? first : 1;
		console->y = first > console->y ? 0 : console->y - first;
		break;
	case 'B':
		console->y += first ? first : 1;
		break;
	case 'C':
		console->x += first ? first : 1;
		break;
	case 'D':
		first = first ? first : 1;
		console->x = first > console->x ? 0 : console->x - first;
		break;
	case 'J':
		if (first == 2)
			erase_cells(console, 0, LINES * COLUMNS);
		else if (!first)
			erase_cells(console, console->y * COLUMNS + console->x,
				    LINES * COLUMNS);
		break;
	case 'K':
		if (!first)
			erase_cells(console, console->y * COLUMNS + console->x,
				    (console->y + 1) * COLUMNS);
		else if (first == 2)
			erase_cells(console, console->y * COLUMNS,
				    (console->y + 1) * COLUMNS);
		break;
	}
	if (console->x >= COLUMNS)
		console->x = COLUMNS - 1;
	if (console->y >= LINES)
		console->y = LINES - 1;
}

static void console_putchar(uint32_t index, uint8_t c)
{
	struct text_console *console = &consoles[index];
	volatile uint16_t *cells = (void *)video;
	uint32_t position, spaces;
	int redraw = 0;

	if (c == 27) {
		console->escape = 1;
		return;
	}
	if (console->escape == 1) {
		console->escape = c == '[' ? 2 : 0;
		console->parameter = 0;
		console->parameters[0] = console->parameters[1] = 0;
		return;
	}
	if (console->escape == 2) {
		uint32_t *parameter = &console->parameters[console->parameter];

		if (c >= '0' && c <= '9') {
			if (*parameter < 1000)
				*parameter = *parameter * 10 + c - '0';
			return;
		}
		if (c == ';') {
			console->parameter = 1;
			return;
		}
		csi_command(console, c);
		console->escape = 0;
		if (index == active_console)
			present();
		return;
	}
	if (c == '\r')
		console->x = 0;
	else if (c == '\n') {
		console->y++;
	} else if (c == '\b') {
		if (console->x)
			console->x--;
		else if (console->y) {
			console->y--;
			console->x = COLUMNS - 1;
		}
	} else if (c == '\t') {
		spaces = 8 - (console->x & 7);
		while (spaces--)
			console_putchar(index, ' ');
		return;
	} else if (c >= 32 && c != 127) {
		position = console->y * COLUMNS + console->x;
		console->cells[position] = (console->attribute << 8) | c;
		if (index == active_console)
			cells[position] = console->cells[position];
		if (++console->x >= COLUMNS) {
			console->x = 0;
			console->y++;
		}
	}
	if (console->y >= LINES) {
		scroll_console(console);
		console->y = LINES - 1;
		redraw = 1;
	}
	if (index == active_console) {
		if (redraw)
			present();
		else {
			xpos = console->x;
			ypos = console->y;
			cursor_set_pos(ypos, xpos);
		}
	}
}

void vga_scroll_up(void)
{
	uint32_t flags = local_irq_save();

	vga_console_init();
	scroll_console(&consoles[active_console]);
	present();
	local_irq_restore(flags);
}

void vga_clear(void)
{
	uint32_t flags = local_irq_save();
	struct text_console *console;

	vga_console_init();
	console = &consoles[active_console];
	erase_cells(console, 0, LINES * COLUMNS);
	console->x = console->y = 0;
	console->escape = 0;
	present();
	cursor_enable();
	local_irq_restore(flags);
}

/* Kernel printf and direct user console output follow the active console. */
void vga_putchar(uint8_t c)
{
	uint32_t flags = local_irq_save();

	vga_console_init();
	if (c == '\n')
		console_putchar(active_console, '\r');
	console_putchar(active_console, c);
	local_irq_restore(flags);
}

void vga_write(tty_t *terminal)
{
	uint32_t flags;
	int8_t c;

	if (!terminal || terminal->console_index >= TTY_COUNT)
		return;
	flags = local_irq_save();
	vga_console_init();
	while (!dequeue_head(&terminal->write, &c))
		console_putchar(terminal->console_index, (uint8_t)c);
	local_irq_restore(flags);
}

uint32_t vga_terminal_column(tty_t *terminal)
{
	if (!terminal || terminal->console_index >= TTY_COUNT)
		return 0;
	return consoles[terminal->console_index].x;
}
