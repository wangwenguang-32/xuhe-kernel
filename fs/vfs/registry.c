#include <vfs.h>
#include <common.h>

static file_system_type_t *file_systems;

file_system_type_t *get_fs_type(const char *name)
{
	file_system_type_t *fs;

	if (!name || !*name)
		return NULL;
	for (fs = file_systems; fs; fs = fs->next) {
		if (streq(name, fs->name))
			return fs;
	}
	return NULL;
}

int register_filesystem(file_system_type_t *fs)
{
	if (!fs || !fs->name || !*fs->name || !fs->get_sb)
		return VFS_ERR_INVALID;
	if (get_fs_type(fs->name))
		return VFS_ERR_EXISTS;
	if (fs->next)
		return VFS_ERR_INVALID;

	INIT_LIST_HEAD(&fs->fs_supers);
	fs->next = file_systems;
	file_systems = fs;
	return 0;
}

int unregister_filesystem(file_system_type_t *fs)
{
	file_system_type_t **link = &file_systems;

	if (!fs)
		return VFS_ERR_INVALID;

	/* Follow the pointer that leads to each entry, including the head. */
	while (*link && *link != fs)
		link = &(*link)->next;
	if (!*link)
		return VFS_ERR_NOT_FOUND;
	if (!list_empty(&fs->fs_supers))
		return VFS_ERR_BUSY;

	*link = fs->next;
	fs->next = NULL;
	return 0;
}
