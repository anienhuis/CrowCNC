#pragma once
#include <lvgl.h>
#include <functional>
#include "network/fluidnc_client.h"

namespace PanelDialog {
inline lv_obj_t *message(const char *title, const char *body) {
    auto box=lv_msgbox_create(nullptr);
    lv_obj_set_width(box,520);
    lv_msgbox_add_title(box,title);
    lv_msgbox_add_text(box,body);
    lv_msgbox_add_close_button(box);
    return box;
}

// Report the setup result after the reply without blocking the jog cancel button.
inline void watchSetup() {
    lv_timer_create([](lv_timer_t *timer){
        if (FluidNCClient::benchSetupBusy()) return;
        lv_timer_delete(timer);
        message("Setup result",FluidNCClient::setupFeedback());
    },250,nullptr);
}

inline void confirm(const char *title, const char *body, const char *label,
                    std::function<void()> action) {
    auto box=message(title,body);
    auto fn=new std::function<void()>(action);
    lv_obj_add_event_cb(box,[](lv_event_t *e){
        delete static_cast<std::function<void()>*>(lv_event_get_user_data(e));
    },LV_EVENT_DELETE,fn);
    lv_obj_add_event_cb(lv_msgbox_add_footer_button(box,"Cancel"),[](lv_event_t *e){
        lv_msgbox_close(static_cast<lv_obj_t*>(lv_event_get_user_data(e)));
    },LV_EVENT_CLICKED,box);
    lv_obj_set_user_data(box,fn);
    lv_obj_add_event_cb(lv_msgbox_add_footer_button(box,label),[](lv_event_t *e){
        auto box=static_cast<lv_obj_t*>(lv_event_get_user_data(e));
        auto action=*static_cast<std::function<void()>*>(lv_obj_get_user_data(box));
        lv_msgbox_close(box);
        action();
    },LV_EVENT_CLICKED,box);
}
}
