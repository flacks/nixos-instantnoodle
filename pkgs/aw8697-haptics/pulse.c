/* SPDX-License-Identifier: GPL-2.0-only */
/* One 100 ms FF_RUMBLE effect. The separately verified canary binding caps
 * both actuator drive registers at 12. Closing this fd flushes its effects. */
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	char name[80] = {0};
	struct ff_effect effect = { .type = FF_RUMBLE, .id = -1,
		.replay = { .length = 100 }, .u.rumble = { .strong_magnitude = 65535 } };
	struct input_event event = { .type = EV_FF, .value = 1 };
	struct timespec wait = { .tv_nsec = 350000000 };
	int fd, error = 1;

	if (argc != 2)
		return 2;
	fd = open(argv[1], O_RDWR | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0) {
		perror("open input");
		return 1;
	}
	if (ioctl(fd, EVIOCGNAME(sizeof(name)), name) < 0 ||
	    strcmp(name, "Awinic AW8697 haptics"))
		goto out;
	if (ioctl(fd, EVIOCSFF, &effect) < 0) {
		perror("upload effect");
		goto out;
	}
	event.code = effect.id;
	if (write(fd, &event, sizeof(event)) != sizeof(event))
		goto out;
	while (nanosleep(&wait, &wait) && errno == EINTR) { }
	event.value = 0;
	if (write(fd, &event, sizeof(event)) != sizeof(event))
		goto out;
	if (ioctl(fd, EVIOCRMFF, effect.id) < 0)
		goto out;
	error = 0;
out:
	close(fd);
	if (!error)
		puts("One 100 ms effect submitted, stopped, erased and closed");
	return error;
}
