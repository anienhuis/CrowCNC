#ifndef UI_TAB_CONTROL_JOYSTICK_H
#define UI_TAB_CONTROL_JOYSTICK_H

#include <lvgl.h>

class UITabControlJoystick {
public:
    static void servicePad(const char *completed);
    static bool padArmed();
    static unsigned timeoutSeconds();
    static bool setTimeoutSeconds(unsigned seconds);
    static void create(lv_obj_t *tab);
};

#endif // UI_TAB_CONTROL_JOYSTICK_H
