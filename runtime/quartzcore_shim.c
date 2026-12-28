/*
 * Clean-Room QuartzCore.framework Shim (v0.3.0)
 *
 * Implements:
 *   - CACurrentMediaTime()
 *   - CATransform3DIdentity, CATransform3DMakeTranslation, CATransform3DMakeScale
 *   - CALayer Objective-C class (layer, setBackgroundColor:, setCornerRadius:,
 *     setBorderWidth:, setOpacity:, setFrame:, addSublayer:, setNeedsDisplay)
 */

#include "darwin_runtime.h"
#include <string.h>

const ca_transform3d_t cm_CATransform3DIdentity = {
    1.0, 0.0, 0.0, 0.0,
    0.0, 1.0, 0.0, 0.0,
    0.0, 0.0, 1.0, 0.0,
    0.0, 0.0, 0.0, 1.0
};

double cm_CACurrentMediaTime(void) {
    return (double)darwin_mach_absolute_time() * 1e-9;
}

ca_transform3d_t cm_CATransform3DMakeTranslation(double tx, double ty, double tz) {
    ca_transform3d_t m = cm_CATransform3DIdentity;
    m.m41 = tx;
    m.m42 = ty;
    m.m43 = tz;
    return m;
}

ca_transform3d_t cm_CATransform3DMakeScale(double sx, double sy, double sz) {
    ca_transform3d_t m = cm_CATransform3DIdentity;
    m.m11 = sx;
    m.m22 = sy;
    m.m33 = sz;
    return m;
}

typedef struct ca_layer_data {
    double x, y, w, h;
    double corner_radius;
    double border_width;
    double opacity;
    cm_u32 bg_argb;
    cm_id  sublayers[32];
    cm_u32 sublayer_count;
} ca_layer_data_t;

static cm_id imp_calayer_layer(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cm_id l = cm_objc_allocInstance("CALayer", sizeof(ca_layer_data_t));
    ca_layer_data_t *ld = (ca_layer_data_t *)cm_objc_instancePayload(l);
    if (ld) ld->opacity = 1.0;
    return l;
}

static cm_id imp_calayer_setCornerRadius(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ca_layer_data_t *ld = (ca_layer_data_t *)cm_objc_instancePayload(self);
    if (ld) ld->corner_radius = cm_objc_get_fp_arg(0);
    return NULL;
}

static cm_id imp_calayer_cornerRadius(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ca_layer_data_t *ld = (ca_layer_data_t *)cm_objc_instancePayload(self);
    cm_objc_set_return_double(ld ? ld->corner_radius : 0.0);
    return NULL;
}

static cm_id imp_calayer_setBorderWidth(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ca_layer_data_t *ld = (ca_layer_data_t *)cm_objc_instancePayload(self);
    if (ld) ld->border_width = cm_objc_get_fp_arg(0);
    return NULL;
}

static cm_id imp_calayer_setOpacity(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ca_layer_data_t *ld = (ca_layer_data_t *)cm_objc_instancePayload(self);
    if (ld) ld->opacity = cm_objc_get_fp_arg(0);
    return NULL;
}

static cm_id imp_calayer_setBgColor(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    ca_layer_data_t *ld = (ca_layer_data_t *)cm_objc_instancePayload(self);
    if (ld && a0) {
        const cm_u32 *cp = (const cm_u32 *)cm_objc_instancePayload((cm_id)a0);
        ld->bg_argb = cp ? *cp : (cm_u32)a0;
    }
    return NULL;
}

static cm_id imp_calayer_setFrame(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ca_layer_data_t *ld = (ca_layer_data_t *)cm_objc_instancePayload(self);
    const double *r = (const double *)cm_objc_get_stack_args();
    if (ld && r) { ld->x = r[0]; ld->y = r[1]; ld->w = r[2]; ld->h = r[3]; }
    return NULL;
}

static cm_id imp_calayer_addSublayer(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    ca_layer_data_t *ld = (ca_layer_data_t *)cm_objc_instancePayload(self);
    if (ld && a0 && ld->sublayer_count < 32) ld->sublayers[ld->sublayer_count++] = (cm_id)a0;
    return NULL;
}

static cm_id imp_calayer_noop(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return NULL;
}

void quartzcore_register_objc_classes(void) {
    cm_objc_registerMethod("CALayer", "layer", imp_calayer_layer);
    cm_objc_registerMethod("CALayer", "setCornerRadius:", imp_calayer_setCornerRadius);
    cm_objc_registerMethod("CALayer", "cornerRadius", imp_calayer_cornerRadius);
    cm_objc_registerMethod("CALayer", "setBorderWidth:", imp_calayer_setBorderWidth);
    cm_objc_registerMethod("CALayer", "setOpacity:", imp_calayer_setOpacity);
    cm_objc_registerMethod("CALayer", "setBackgroundColor:", imp_calayer_setBgColor);
    cm_objc_registerMethod("CALayer", "setFrame:", imp_calayer_setFrame);
    cm_objc_registerMethod("CALayer", "addSublayer:", imp_calayer_addSublayer);
    cm_objc_registerMethod("CALayer", "setNeedsDisplay", imp_calayer_noop);
    cm_objc_registerMethod("CALayer", "setMasksToBounds:", imp_calayer_noop);
}
