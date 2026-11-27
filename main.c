// SPDX-License-Identifier: MPL-2.0

#define _POSIX_C_SOURCE 202405L

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fcntl.h>
#include <unistd.h>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_video.h>

#include <libevdev/libevdev.h>

typedef struct {
	unsigned int width;
	unsigned int height;
	SDL_Window *window;
	SDL_Renderer *renderer;
} Graphics_Context;

typedef struct {
	struct libevdev *evdev;
} Input_Context;

typedef struct {
	unsigned int x;
	unsigned int y;
	unsigned int code;
	SDL_Texture *texturePress;
	SDL_Texture *textureRelease;
	char *pathPress;
	char *pathRelease;
	bool pressed;
} Key_Binding;

typedef struct {
	size_t nBindings;
	Key_Binding *bindings;
} Binding_Context;

static int
parse_unsigned_int(const char *str, unsigned int *out)
{
	char *end = NULL;
	*out = strtoul(str, &end, 0);

	return !*end;
}

static void
parse_key_binding(Binding_Context *bctx, const char *arg)
{
	bctx->nBindings++;
	bctx->bindings = realloc(bctx->bindings,
				 sizeof(*bctx->bindings) * bctx->nBindings);

	Key_Binding *b = &bctx->bindings[bctx->nBindings - 1];
	memset(b, 0, sizeof(*b));

	int n = sscanf(arg, "%u,%u:%u:%m[^:]:%ms",
		       &b->x, &b->y, &b->code,
		       &b->pathPress, &b->pathRelease);
	if (n != 5) {
		fprintf(stderr, "Invalid binding specifier \"%s\"\n", arg);
		exit(1);
	}
}

static void
check_error(bool err)
{
	if (!err) {
		fprintf(stderr, "%s\n", SDL_GetError());
		exit(1);
	}
}

static void
load_texture_from_file(SDL_Renderer *renderer, SDL_Texture **texture,
		       const char *file)
{
	SDL_IOStream *ios = SDL_IOFromFile(file, "r");
	check_error(ios);

	SDL_Surface *surface = SDL_LoadSurface_IO(ios, true);
	check_error(surface);

	*texture = SDL_CreateTextureFromSurface(renderer, surface);
	check_error(*texture);

	SDL_DestroySurface(surface);
}

static void
load_binding_textures(Graphics_Context *gctx, Binding_Context *bctx)
{
	SDL_Renderer *renderer = gctx->renderer;

	for (size_t i = 0; i < bctx->nBindings; i++) {
		Key_Binding *b = &bctx->bindings[i];

		load_texture_from_file(renderer,
				       &b->texturePress, b->pathPress);
		load_texture_from_file(renderer,
				       &b->textureRelease, b->pathRelease);

		free(b->pathPress);
		free(b->pathRelease);
	}
}

static Key_Binding *
find_key_binding(Binding_Context *bctx, struct input_event *ev)
{
	for (size_t i = 0; i < bctx->nBindings; i++) {
		Key_Binding *b = &bctx->bindings[i];

		if (b->code == ev->code)
			return b;
	}

	return NULL;
}

static void
update_key_state(Input_Context *ictx, Binding_Context *bctx)
{
	int ret;

	do {
		struct input_event ev;
		ret = libevdev_next_event(ictx->evdev,
					  LIBEVDEV_READ_FLAG_NORMAL, &ev);

		if (ret == LIBEVDEV_READ_STATUS_SUCCESS) {
			if (ev.type != EV_KEY)
				continue;

			if (ev.value != 0 && ev.value != 1)
				continue;

			Key_Binding *b = find_key_binding(bctx, &ev);
			if (!b)
				continue;

			b->pressed = ev.value == 1;
		} else if (ret < 0 && ret != -EAGAIN) {
			fprintf(stderr,
				"Failed to read from event device: %s\n",
				strerror(ret));
			exit(1);
		}
	} while (ret != -EAGAIN);
}

static void
redraw(Graphics_Context *gctx, Binding_Context *bctx)
{
	bool err;

	err = SDL_SetRenderDrawColor(gctx->renderer, 0, 0, 0, 0);
	check_error(err);

	err = SDL_RenderFillRect(gctx->renderer, NULL);
	check_error(err);

	for (size_t i = 0; i < bctx->nBindings; i++) {
		Key_Binding *b = &bctx->bindings[i];
		SDL_Texture *t = b->pressed ? b->texturePress :
					      b->textureRelease;

		SDL_FRect dst = { .x = b->x, .y = b->y };
		err = SDL_GetTextureSize(t, &dst.w, &dst.h);
		check_error(err);

		SDL_RenderTexture(gctx->renderer, t, NULL, &dst);
	}

	err = SDL_RenderPresent(gctx->renderer);
	check_error(err);
}

int
main(int argc, char * const argv[])
{
	const char *evdevPath = NULL;
	Binding_Context bctx = {
		.nBindings	= 0,
		.bindings	= NULL,
	};
	Graphics_Context gctx = { .width = 0, .height = 0 };

	int opt;
	while ((opt = getopt(argc, argv, "b:e:h:w:")) != -1) {
		switch (opt) {
		case 'e':
			evdevPath = optarg;
			break;
		case 'b':
			parse_key_binding(&bctx, optarg);
			break;
		case 'w':
			if (!parse_unsigned_int(optarg, &gctx.width)) {
				fprintf(stderr, "Invalid width \"%s\"\n",
					optarg);
				exit(1);
			}
			break;
		case 'h':
			if (!parse_unsigned_int(optarg, &gctx.height)) {
				fprintf(stderr, "Invalid height \"%s\"\n",
					optarg);
				exit(1);
			}
			break;
		case '?':
			return 1;
		}
	}

	if (!evdevPath) {
		fprintf(stderr, "-e is required\n");
		exit(1);
	}

	if (!gctx.width || !gctx.height) {
		fprintf(stderr, "-w and -h are required\n");
		exit(1);
	}

	bool err = SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS);
	check_error(err);

	err = SDL_CreateWindowAndRenderer("keystroke", gctx.width, gctx.height,
					  SDL_WINDOW_BORDERLESS		|
					  SDL_WINDOW_TRANSPARENT,
					  &gctx.window, &gctx.renderer);
	check_error(err);

	load_binding_textures(&gctx, &bctx);

	err = SDL_SetRenderVSync(gctx.renderer, 1);
	check_error(err);

	// This isn't supported on many platforms, and newer SDL starts to
	// return an error in this case.
	SDL_SetWindowAlwaysOnTop(gctx.window, true);

	int fd = open(evdevPath, O_RDONLY | O_NONBLOCK);
	if (fd < 0) {
		perror("Failed to open event device");
		return 1;
	}

	Input_Context ictx;
	int ret = libevdev_new_from_fd(fd, &ictx.evdev);
	if (ret < 0) {
		fprintf(stderr, "Failed to initialize libevdev: %s\n",
			strerror(ret));
		return 1;
	}

	while (1) {
		SDL_Event event;
		while (SDL_PollEvent(&event)) {
			if (event.type == SDL_EVENT_QUIT)
				goto exit;
		}

		update_key_state(&ictx, &bctx);
		redraw(&gctx, &bctx);
	}

exit:
	close(fd);

	for (size_t i = 0; i < bctx.nBindings; i++) {
		Key_Binding *b = &bctx.bindings[i];
		SDL_DestroyTexture(b->texturePress);
		SDL_DestroyTexture(b->textureRelease);
	}
	free(bctx.bindings);

	libevdev_free(ictx.evdev);
	close(fd);

	SDL_DestroyRenderer(gctx.renderer);
	SDL_DestroyWindow(gctx.window);
	SDL_Quit();

	return 0;
}
