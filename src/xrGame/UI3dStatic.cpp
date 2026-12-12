#include "stdafx.h"
#include "UI3dStatic.h"
#include "gameobject.h"
#include "../../Include/xrRender/RenderVisual.h"
#include "../xrEngine/device.h"
#include "Level.h"
#include "script_attachment_manager.h"
#include "ui_base.h"
#include "ui/UIScrollView.h"

#include <algorithm>

namespace
{
constexpr u32 UI_3D_ICON_ATLAS_PADDING = 4;
constexpr u32 UI_3D_ICON_FILTER_MARGIN = 6;
LPCSTR UI_3D_ICON_ATLAS_TEXTURE = "$user$ui_3d_icons";

xr_vector<CUI3dStatic*> ui_3d_statics;
xr_vector<UI3DIconModel> ui_models;

bool IsEffectivelyVisible(CUIWindow* window)
{
    Frect window_rect;
    window->GetAbsoluteRect(window_rect);
    const Frect screen_rect = {0.f, 0.f, UI_BASE_WIDTH, UI_BASE_HEIGHT};
    if (!screen_rect.intersected(window_rect))
        return false;

    for (CUIWindow* current = window; current; current = current->GetParent())
    {
        if (!current->IsShown())
            return false;

        CUIScrollView* scroll_view = smart_cast<CUIScrollView*>(current);
        if (scroll_view)
        {
            Frect visible_rect;
            scroll_view->GetVisibleRect(visible_rect);
            if (!visible_rect.intersected(window_rect))
                return false;
        }
    }
    return true;
}
}

CUI3dStatic::CUI3dStatic()
{
    m_angle.set(0.f, 0.f, 0.f);
    ui_3d_statics.push_back(this);
}

CUI3dStatic::~CUI3dStatic()
{
    ui_3d_statics.erase(std::remove(ui_3d_statics.begin(), ui_3d_statics.end(), this), ui_3d_statics.end());

    if (m_pFakeVisual)
        ::Render->model_Delete(m_pFakeVisual);
}

void CUI3dStatic::PrepareAtlas()
{
    u32 atlas_target_width, atlas_target_height;
    float resolution;
    if (!::Render->GetUI3DIconAtlasInfo(atlas_target_width, atlas_target_height, resolution))
        return;

    // Menu rendering can reach here before the deferred Lua/UI frame job has joined.
    Device.JoinFrameJobForLua();
    if (ui_3d_statics.empty())
        return;

    struct AtlasRequest
    {
        CUI3dStatic* widget;
        u32 width;
        u32 height;
        u32 content_width;
        u32 content_height;
        u32 margin_x;
        u32 margin_y;
        float draw_width;
        float draw_height;
    };

    xr_vector<AtlasRequest> requests;
    requests.reserve(ui_3d_statics.size());

    for (CUI3dStatic* widget : ui_3d_statics)
    {
        widget->m_atlasFrame = u32(-1);
        if (widget->GetWidth() <= 0.f || widget->GetHeight() <= 0.f || !IsEffectivelyVisible(widget) ||
            (!widget->m_pFakeVisual && !widget->GetCurrentItem()))
            continue;

        Fvector2 physical_size;
        physical_size.set(widget->GetWidth(), widget->GetHeight());
        UI().ClientToScreenScaled(physical_size);
        const u32 width = _max(1u, u32(ceilf(physical_size.x * resolution)));
        const u32 height = _max(1u, u32(ceilf(physical_size.y * resolution)));

        // Reserve space for model scale overflow and the filter/shadow taps.
        const float scale_overflow = _max(0.f, _abs(widget->m_scale) - 1.f);
        const u32 margin_x = UI_3D_ICON_FILTER_MARGIN +
            u32(ceilf(float(width) * scale_overflow * 0.5f));
        const u32 margin_y = UI_3D_ICON_FILTER_MARGIN +
            u32(ceilf(float(height) * scale_overflow * 0.5f));
        const u32 atlas_width = width + margin_x * 2;
        const u32 atlas_height = height + margin_y * 2;
        if (atlas_width + UI_3D_ICON_ATLAS_PADDING * 2 > atlas_target_width ||
            atlas_height + UI_3D_ICON_ATLAS_PADDING * 2 > atlas_target_height)
            continue;

        requests.push_back({widget, atlas_width, atlas_height, width, height, margin_x, margin_y,
            physical_size.x, physical_size.y});
    }

    if (requests.empty())
        return;

    std::sort(requests.begin(), requests.end(), [](const AtlasRequest& left, const AtlasRequest& right)
    {
        return left.height > right.height;
    });

    // Height-sorted shelf packing leaves padding around each filtered icon rectangle.
    u32 x = UI_3D_ICON_ATLAS_PADDING;
    u32 y = UI_3D_ICON_ATLAS_PADDING;
    u32 shelf_height = 0;
    xr_vector<CUI3dStatic*> packed;
    packed.reserve(requests.size());

    for (const AtlasRequest& request : requests)
    {
        if (x + request.width + UI_3D_ICON_ATLAS_PADDING > atlas_target_width)
        {
            x = UI_3D_ICON_ATLAS_PADDING;
            y += shelf_height + UI_3D_ICON_ATLAS_PADDING * 2;
            shelf_height = 0;
        }
        if (y + request.height + UI_3D_ICON_ATLAS_PADDING > atlas_target_height)
            continue;

        request.widget->m_atlasRect.set(float(x), float(y), float(x + request.width), float(y + request.height));
        request.widget->m_atlasContentRect.set(float(x + request.margin_x), float(y + request.margin_y),
            float(x + request.margin_x + request.content_width),
            float(y + request.margin_y + request.content_height));
        request.widget->m_atlasDrawMargin.set(
            float(request.margin_x) * request.draw_width / float(request.content_width),
            float(request.margin_y) * request.draw_height / float(request.content_height));
        packed.push_back(request.widget);
        x += request.width + UI_3D_ICON_ATLAS_PADDING * 2;
        shelf_height = _max(shelf_height, request.height);
    }

    if (packed.empty() || !::Render->BeginUI3DIconAtlas())
        return;

    for (CUI3dStatic* widget : packed)
    {
        const auto& rect = widget->m_atlasRect;
        Irect clip;
        clip.set(iFloor(rect.left), iFloor(rect.top), iCeil(rect.right), iCeil(rect.bottom));
        widget->DrawModel(widget->m_atlasContentRect, float(atlas_target_width), float(atlas_target_height), &clip);
    }
    ::Render->EndUI3DIconAtlas();

    for (CUI3dStatic* widget : packed)
        widget->m_atlasFrame = Device.dwFrame;
}


void CUI3dStatic::FromTargetToItem(float x, float y, float target_width, float target_height,
    float target_aspect, float& x_item, float& y_item)
{
    const float halfwidth = target_width * 0.5f;
    const float halfheight = target_height * 0.5f;
    const float half_view_height = UI_3D_ICON_ORTHO_HEIGHT * 0.5f;
    const float half_view_width = half_view_height / target_aspect;

    x_item = (x - halfwidth) * half_view_width / halfwidth;
    y_item = (halfheight - y) * half_view_height / halfheight;
}

void CUI3dStatic::Draw()
{
    Device.JoinFrameJobForLua();
    if (!GetCurrentItem() && !m_pFakeVisual)
    {
        inherited::Draw();
        return;
    }

    if (m_atlasFrame == Device.dwFrame)
    {
        if (!m_atlasShaderCreated)
        {
            m_atlasItem.CreateShader(UI_3D_ICON_ATLAS_TEXTURE);
            m_atlasShaderCreated = true;
        }
        Frect rect;
        GetAbsoluteRect(rect);
        Fvector2 margin = m_atlasDrawMargin;
        UI().ClientToScreenScaledWidth(margin.x);
        UI().ClientToScreenScaledHeight(margin.y);
        m_atlasItem.SetPos(rect.left - margin.x, rect.top - margin.y);
        m_atlasItem.SetSize(Fvector2().set(rect.width() + margin.x * 2.f, rect.height() + margin.y * 2.f));
        m_atlasItem.SetTextureRect(m_atlasRect);
        m_atlasItem.SetTextureColor(GetTextureColor());
        // Rotation is already part of the 3D model transform. Inventory cells
        // may also carry a 2D heading for their ordinary texture icon; applying
        // it here would rotate the completed 3D icon a second time.
        m_atlasItem.Render();
        CUIWindow::Draw();
        return;
    }

    // Use the direct-render path when this widget was not packed this frame.
    Frect rect;
    GetAbsoluteRect(rect);
    DrawModel(rect, UI_BASE_WIDTH, UI_BASE_HEIGHT);

    // Draw children without rendering the inherited 2D texture over the model.
    CUIWindow::Draw();
}

void CUI3dStatic::DrawModel(const Frect& rect, float width, float height, const Irect* atlas_clip)
{
    if (rect.width() <= 0.f || rect.height() <= 0.f)
        return;

    CGameObject* item = GetCurrentItem();
    IRenderVisual* visual = item ? item->Visual() : m_pFakeVisual;
    if (!visual)
        return;

    auto* skeleton = visual->dcast_PKinematics();
    if (skeleton)
        skeleton->CalculateBones(TRUE);

    // Virtual UI coordinates stretch to the physical screen. Fit the model
    // against the real viewport aspect so models retain their proportions.
    const float aspect = ::Render->UI3DIconAspect();
    const auto matrix = FitVisual(visual->getVisData(), rect, width, height, aspect);
    ui_models.clear();
    ui_models.push_back({visual, matrix});
    if (item)
    {
        for (const auto& pair : *item->GetAttachments())
            if (pair.second->GetType() == eSA_World)
                AddAttachment(pair.second, matrix, skeleton);
    }

    ::Render->DrawUI3DIcon(ui_models, GetTextureColor(), atlas_clip);
    ui_models.clear();
}

CGameObject* CUI3dStatic::GetCurrentItem() const
{
    const auto token = m_item.lock();
    if (!token || !token->object || !g_pGameLevel)
        return nullptr;
    auto& object = token->object->object();
    if (object.getDestroy() || !object.Visual() || Level().Objects.net_Find(object.ID()) != &object)
        return nullptr;
    return &object;
}

Fmatrix CUI3dStatic::FitVisual(const vis_data& vis_data, const Frect& target_rect,
    float target_width, float target_height, float target_aspect) const
{
    float x1, y1, x2, y2;

    FromTargetToItem(target_rect.left, target_rect.top, target_width, target_height, target_aspect, x1, y1);
    FromTargetToItem(target_rect.right, target_rect.bottom, target_width, target_height, target_aspect, x2, y2);

    const float available_width = _abs(x2 - x1);
    const float available_height = _abs(y2 - y1);

    Fvector box_center;
    vis_data.box.getcenter(box_center);

    Fmatrix fit_transform;
    fit_transform.translate(-box_center.x, -box_center.y, -box_center.z);
    fit_transform.mulA_43(Fmatrix().setHPB(m_angle));

    // Measure the model after applying the requested icon rotation. Fitting
    // these projected X/Y extents makes m_scale == 1 fill the available icon
    // rectangle while preserving the model's aspect ratio.
    Fbox rotated_box;
    rotated_box.xform(vis_data.box, fit_transform);
    Fvector rotated_size;
    Fvector rotated_center;
    rotated_box.getsize(rotated_size);
    rotated_box.getcenter(rotated_center);

    float scale;
    if (rotated_size.x > EPS_S && rotated_size.y > EPS_S)
        scale = _min(available_width / rotated_size.x, available_height / rotated_size.y) * m_scale;
    else
        scale = _min(available_width, available_height) / _max(vis_data.sphere.R * 2.f, EPS_S) * m_scale;

    // Numerical and asymmetric-box offsets are removed after rotation so the
    // fitted projected bounds are centered in the UI rectangle.
    fit_transform.mulA_43(Fmatrix().translate(-rotated_center.x, -rotated_center.y, -rotated_center.z));
    float right_item_offset, up_item_offset;

    FromTargetToItem((target_rect.left + target_rect.right) * 0.5f,
        (target_rect.top + target_rect.bottom) * 0.5f, target_width, target_height, target_aspect,
        right_item_offset, up_item_offset);

    fit_transform.mulA_43(Fmatrix().scale(scale, scale, scale));
    fit_transform.mulA_43(Fmatrix().translate(right_item_offset, up_item_offset, UI_3D_ICON_DISTANCE));

    return fit_transform;
}

void CUI3dStatic::AddAttachment(script_attachment* att, const Fmatrix& matrix, IKinematics* parent)
{
    auto* visual = att->renderable.visual;
    if (!visual)
        return;
    Fmatrix trans = matrix;
    if (parent)
        trans.mulB_43(att->BoneTransform(parent));
    trans.mulB_43(att->GetOffset());

    ui_models.push_back({visual, trans});
    auto* skeleton = visual->dcast_PKinematics();
    if (skeleton)
        skeleton->CalculateBones(TRUE);

    for (auto& pair : *att->GetAttachments())
    {
        script_attachment* cat = pair.second;
        if (cat->GetType() != eSA_World) continue;

        AddAttachment(cat, trans, skeleton);
    }
}

void CUI3dStatic::SetObject(CScriptGameObject* obj)
{
    if (m_pFakeVisual)
        ::Render->model_Delete(m_pFakeVisual);
    m_item = obj ? obj->lifetime() : std::weak_ptr<CScriptGameObject::lifetime_token>{};
}

void CUI3dStatic::SetVisual(LPCSTR name)
{
    m_item.reset();
    if (m_pFakeVisual)
        ::Render->model_Delete(m_pFakeVisual);
    if (!name || !*name)
        return;

    string_path filename;
    strconcat(sizeof(filename), filename, name, strext(name) ? "" : ".ogf");
    if (FS.exist("$game_meshes$", filename))
        m_pFakeVisual = ::Render->model_Create(name);
}
