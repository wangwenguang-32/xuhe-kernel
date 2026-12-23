#include <highmem.h>
#include <direct_map.h>
#include <physical_memory.h>
#include <paging.h>
#include <kernel.h>
#include <irqflags.h>

#define PKMAP_TABLES (PKMAP_SIZE / PAGE_TABLE_MAP_SIZE)
#define PKMAP_SLOTS (PKMAP_TABLES * PAGE_TABLE_ENTRIES)
#define PKMAP_HASH_SIZE 256U
#define NO_SLOT 0xffffffffU

/* Low-memory table pages are allocated at boot and kept for kernel lifetime.
 * Install all PDEs before tasks copy them; every task shares these tables. */
static page_table_t *pkmap_tables[PKMAP_TABLES];
static struct {
	uint32_t physical;
	uint32_t users;
	uint32_t next; /* Hash chain while occupied, free list otherwise. */
} mappings[PKMAP_SLOTS];
static uint32_t buckets[PKMAP_HASH_SIZE];
static uint32_t free_head = NO_SLOT;
static int ready;

int highmem_is_ready(void)
{
	return ready;
}

static uint32_t mapping_hash(uint32_t physical)
{
	return (physical >> 12) & (PKMAP_HASH_SIZE - 1);
}

/* IRQ exclusion is needed only while changing the shared mapping metadata. */
int highmem_init(void)
{
	uint32_t flags = local_irq_save(), first = PKMAP_START >> 22;
	uint32_t physical[PKMAP_TABLES], i, count = 0;
	int result = -1;

	if (ready) {
		result = 0;
		goto out;
	}
	if (!kernel_page_directory || !direct_map_is_ready())
		goto out;
	/* Reject occupied slots before allocating or publishing anything. */
	for (i = 0; i < PKMAP_TABLES; i++)
		if (kernel_page_directory->entries[first + i])
			goto out;
	/* GFP_KERNEL keeps tables directly accessible, even before high-memory
	 * pages are enabled. GFP_ZERO clears every PTE without using PKMAP.
	 */
	for (i = 0; i < PKMAP_TABLES; i++) {
		physical[i] = alloc_page(GFP_KERNEL | __GFP_ZERO);
		if (!physical[i])
			goto failed;
		pkmap_tables[i] = direct_map_pointer(physical[i]);
		if (!pkmap_tables[i]) {
			free_page(physical[i]);
			goto failed;
		}
		count++;
	}
	for (i = 0; i < PKMAP_HASH_SIZE; i++)
		buckets[i] = NO_SLOT;
	for (i = 0; i < PKMAP_SLOTS; i++) {
		mappings[i].physical = 0;
		mappings[i].users = 0;
		mappings[i].next = i + 1;
	}
	mappings[PKMAP_SLOTS - 1].next = NO_SLOT;
	free_head = 0;
	for (i = 0; i < PKMAP_TABLES; i++)
		kernel_page_directory->entries[first + i] = physical[i] | PAGE_PRESENT | PAGE_WRITE;
	ready = 1;
	result = 0;
	goto out;
failed:
	/* No PDE has been published: release only this attempt's table pages. */
	while (count) {
		count--;
		pkmap_tables[count] = 0;
		free_page(physical[count]);
	}
out:
	local_irq_restore(flags);
	return result;
}

void *kmap_page(uint32_t physical)
{
	uint32_t flags, bucket, slot, address;
	void *pointer = 0;

	if (physical & (PAGE_SIZE - 1))
		return 0;
	flags = local_irq_save();
	if (!physical_page_refcount(physical))
		goto out;
	pointer = direct_map_pointer(physical);
	if (pointer || !ready)
		goto out;
	bucket = mapping_hash(physical);
	for (slot = buckets[bucket]; slot != NO_SLOT;
	     slot = mappings[slot].next) {
		if (mappings[slot].physical != physical)
			continue;
		if (mappings[slot].users == 0xffffffffU)
			goto out;
		mappings[slot].users++;
		pointer = (void *)(PKMAP_START + slot * PAGE_SIZE);
		goto out;
	}
	slot = free_head;
	if (slot == NO_SLOT || physical_page_get(physical))
		goto out;
	free_head = mappings[slot].next;
	mappings[slot].physical = physical;
	mappings[slot].users = 1;
	mappings[slot].next = buckets[bucket];
	buckets[bucket] = slot;
	pkmap_tables[slot / PAGE_TABLE_ENTRIES]->entries[
		slot % PAGE_TABLE_ENTRIES] = physical | PAGE_PRESENT | PAGE_WRITE;
	address = PKMAP_START + slot * PAGE_SIZE;
	__asm__ volatile("invlpg (%0)" : : "r"(address) : "memory");
	pointer = (void *)address;
out:
	local_irq_restore(flags);
	return pointer;
}

int kunmap_page(void *pointer)
{
	uint32_t address = (uint32_t)pointer, physical, flags, slot;
	uint32_t *link;
	int result = -1;

	if (!pointer || (address & (PAGE_SIZE - 1)))
		return -1;
	flags = local_irq_save();
	if (!direct_map_physical(pointer, &physical)) {
		result = 0;
		goto out;
	}
	if (!ready || address < PKMAP_START)
		goto out;
	slot = (address - PKMAP_START) / PAGE_SIZE;
	if (slot >= PKMAP_SLOTS || !mappings[slot].users)
		goto out;
	if (mappings[slot].users > 1) {
		mappings[slot].users--;
		result = 0;
		goto out;
	}
	physical = mappings[slot].physical;
	link = &buckets[mapping_hash(physical)];
	while (*link != NO_SLOT && *link != slot)
		link = &mappings[*link].next;
	if (*link == NO_SLOT)
		goto out;
	*link = mappings[slot].next;
	pkmap_tables[slot / PAGE_TABLE_ENTRIES]->entries[
		slot % PAGE_TABLE_ENTRIES] = 0;
	/* No global PTE bit: other UP address spaces flush on CR3 reload. */
	__asm__ volatile("invlpg (%0)" : : "r"(address) : "memory");
	mappings[slot].physical = 0;
	mappings[slot].users = 0;
	mappings[slot].next = free_head;
	free_head = slot;
	result = physical_page_put(physical);
out:
	local_irq_restore(flags);
	return result;
}
