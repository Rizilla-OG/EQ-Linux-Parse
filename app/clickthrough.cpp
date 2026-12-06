// clickthrough.cpp -- lets mouse clicks fall through a window to the game.
//
// SDL has no call for this, but on X11 (which the app asks for, see
// main.cpp) the SHAPE extension can give a window an empty input region:
// it still draws, but the X server hands every click to whatever is
// underneath. Setting the input shape back to "none" undoes it.
//
// Kept in its own file because the X11 headers #define words like None,
// Bool and Status that would clash with the rest of the app.

#include <SDL3/SDL.h>

#include <X11/Xlib.h>
#include <X11/extensions/shape.h>

bool Window_SetClickThrough (SDL_Window *window, bool through)
{
	if (!window || SDL_strcmp(SDL_GetCurrentVideoDriver(), "x11") != 0)
		return false;

	SDL_PropertiesID	props = SDL_GetWindowProperties(window);
	Display				*display = static_cast<Display *>(SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr));
	Window				xwindow = (Window)SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
	if (!display || !xwindow)
		return false;

	int	event_base, error_base;
	if (!XShapeQueryExtension(display, &event_base, &error_base))
		return false;

	if (through)
		XShapeCombineRectangles(display, xwindow, ShapeInput, 0, 0, nullptr, 0, ShapeSet, Unsorted);	// empty: no clicks land here
	else
		XShapeCombineMask(display, xwindow, ShapeInput, 0, 0, None, ShapeSet);	// back to the whole window
	XFlush(display);
	return true;
}
