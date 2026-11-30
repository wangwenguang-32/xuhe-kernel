#include <apic.h>
#include <mm_lock.h>
#include <rtc.h>
#include <process.h>
#include <scheduler.h>

/* Keep the timer vector consistent with the timer entry installed in IDT. */
#define LAPIC_TIMER_DEFAULT_VECTOR 0x20U
#define LAPIC_TIMER_DEFAULT_INITIAL_COUNT 0x10000U
#define LAPIC_TIMER_DEFAULT_DIVISOR 128U

#define CALIBRATION_POLL_LIMIT 10000000U

static int lapic_timer_divisor_encode(uint32_t divisor, uint32_t *encoded)
{
	switch (divisor) {
	case 1:
		*encoded = 0x0b;
		break;
	case 2:
		*encoded = 0x00;
		break;
	case 4:
		*encoded = 0x01;
		break;
	case 8:
		*encoded = 0x02;
		break;
	case 16:
		*encoded = 0x03;
		break;
	case 32:
		*encoded = 0x08;
		break;
	case 64:
		*encoded = 0x09;
		break;
	case 128:
		*encoded = 0x0a;
		break;
	default:
		return -1;
	}
	return 0;
}

int lapic_timer_init_default(void)
{
	return lapic_timer_init_periodic(LAPIC_TIMER_DEFAULT_VECTOR,
					 LAPIC_TIMER_DEFAULT_INITIAL_COUNT,
					 LAPIC_TIMER_DEFAULT_DIVISOR);
}

int lapic_timer_init_periodic(uint8_t vector, uint32_t initial_count,
			      uint32_t divisor)
{
	uint32_t flags, encoded;

	if (!apic_is_ready() || !initial_count || vector < 0x20 ||
	    vector == 0x80 || vector == (lapic_read(LAPIC_SVR) & 0xffU) ||
	    lapic_timer_divisor_encode(divisor, &encoded))
		return -1;
	flags = mm_irq_save();
	/* Stop the previous counter before replacing its vector and divisor. */
	lapic_write(LAPIC_LVT_TIMER, LAPIC_LVT_MASKED | vector);
	lapic_write(LAPIC_TIMER_INIT_CNT, 0);
	lapic_write(LAPIC_TIMER_DIV_CFG, encoded);
	lapic_write(LAPIC_LVT_TIMER, vector | LAPIC_TIMER_PERIODIC);
	lapic_write(LAPIC_TIMER_INIT_CNT, initial_count);
	mm_irq_restore(flags);
	return 0;
}

void lapic_timer_stop(void)
{
	uint32_t flags;

	if (!apic_is_ready())
		return;
	flags = mm_irq_save();
	lapic_write(LAPIC_LVT_TIMER,
		    lapic_read(LAPIC_LVT_TIMER) | LAPIC_LVT_MASKED);
	lapic_write(LAPIC_TIMER_INIT_CNT, 0);
	mm_irq_restore(flags);
}

uint32_t lapic_timer_current_count(void)
{
	return apic_is_ready() ? lapic_read(LAPIC_TIMER_CUR_CNT) : 0;
}

/* Only compare raw seconds: equality works for binary and BCD RTC modes. */
static int rtc_sample_second(uint8_t *second)
{
	if (rtc_read_register(RTC_REG_STATUS_A) & RTC_STATUS_A_UIP)
		return -1;
	*second = rtc_read_register(RTC_REG_SECOND);
	if (rtc_read_register(RTC_REG_STATUS_A) & RTC_STATUS_A_UIP)
		return -1;
	return 0;
}

static int rtc_wait_second_change(uint8_t previous, uint8_t *second)
{
	uint32_t polls;

	for (polls = 0; polls < CALIBRATION_POLL_LIMIT; polls++) {
		if (!rtc_sample_second(second) && *second != previous)
			return 0;
		__asm__ volatile("pause" ::: "memory");
	}
	return -1;
}

uint32_t lapic_timer_calibrate_frequency(uint32_t divisor)
{
	uint32_t flags, encoded, old_lvt, old_divisor, count = 0, polls;
	uint8_t second;

	if (!apic_is_ready() || lapic_timer_divisor_encode(divisor, &encoded))
		return 0;
	flags = mm_irq_save();
	/* Do not disrupt an active scheduler timer. */
	if (lapic_read(LAPIC_TIMER_INIT_CNT)) {
		mm_irq_restore(flags);
		return 0;
	}
	old_lvt = lapic_read(LAPIC_LVT_TIMER);
	old_divisor = lapic_read(LAPIC_TIMER_DIV_CFG);
	lapic_write(LAPIC_LVT_TIMER, (old_lvt & 0xffU) | LAPIC_LVT_MASKED);
	lapic_write(LAPIC_TIMER_DIV_CFG, encoded);
	for (polls = 0; polls < CALIBRATION_POLL_LIMIT; polls++)
		if (!rtc_sample_second(&second))
			break;
	if (polls == CALIBRATION_POLL_LIMIT ||
	    rtc_wait_second_change(second, &second))
		goto out;
	/* A masked LAPIC timer still counts; never deliver a calibration IRQ. */
	lapic_write(LAPIC_TIMER_INIT_CNT, UINT32_MAX);
	if (rtc_wait_second_change(second, &second))
		goto out;
	count = lapic_read(LAPIC_TIMER_CUR_CNT);
	/* Zero means expiry, so the one-second measurement cannot be trusted. */
	count = count ? UINT32_MAX - count : 0;
out:
	lapic_write(LAPIC_TIMER_INIT_CNT, 0);
	lapic_write(LAPIC_TIMER_DIV_CFG, old_divisor);
	lapic_write(LAPIC_LVT_TIMER, old_lvt);
	mm_irq_restore(flags);
	return count;
}

void timer_interrupt_handler(void)
{
	/* Acknowledge before schedule() can switch away from this stack. */
	lapic_eoi();
	if (!current || current->state != TASK_RUNNING)
		return;
	if (current->time_slice)
		current->time_slice--;
	if (!current->time_slice)
		schedule();
}
