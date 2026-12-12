#pragma once

#include "ui/UIStatic.h"
#include "script_game_object.h"

class script_attachment;

class CUI3dStatic : public CUIStatic
{
    using inherited = CUIStatic;

public:
    CUI3dStatic();
    ~CUI3dStatic() override;

    static void PrepareAtlas();
    void Draw() override;
    void SetObject(CScriptGameObject* obj);
    void SetVisual(LPCSTR name);
    void SetRotation(float x, float y, float z)
    {
        if (_valid(x) && _valid(y) && _valid(z))
            m_angle.set(x, y, z);
    }
    void SetScale(float scale) { if (_valid(scale)) m_scale = clampr(scale, 0.f, 16.f); }

private:
    static void FromTargetToItem(float x, float y, float width, float height, float aspect, float& out_x, float& out_y);
    void DrawModel(const Frect& rect, float width, float height, const Irect* atlas_clip = nullptr);
    void AddAttachment(script_attachment* attachment, const Fmatrix& matrix, IKinematics* parent);
    Fmatrix FitVisual(const vis_data& visual, const Frect& rect, float width, float height, float aspect) const;
    CGameObject* GetCurrentItem() const;

    std::weak_ptr<CScriptGameObject::lifetime_token> m_item;
    IRenderVisual* m_pFakeVisual = nullptr;
    Fvector m_angle;
    float m_scale = 1.f;
    CUIStaticItem m_atlasItem;
    Frect m_atlasRect;
    Frect m_atlasContentRect;
    Fvector2 m_atlasDrawMargin;
    u32 m_atlasFrame = u32(-1);
    bool m_atlasShaderCreated = false;
};
