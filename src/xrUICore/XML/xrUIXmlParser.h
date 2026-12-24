#pragma once
#include "xrCore/XML/XMLDocument.hpp"

class XRUICORE_API CUIXml : public XMLDocument
{
    int m_dbg_id;

public:
    CUIXml();
    virtual ~CUIXml();

    // xrMPE: разметка мода в пикселях экрана 1080p с привязкой к краям (anchor="bot-right" и др.).
    bool m_pixel_layout{ false };

    virtual shared_str correct_file_name(pcstr path, pcstr fn);
};
