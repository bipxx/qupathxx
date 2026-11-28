#pragma once
#include "qupathxx/core.hpp"
#include "decimal_quantity.hpp"
#include "gui_dialogs.hpp"
#include <array>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <string_view>

namespace qpx::detail {
class CalibrationEditor {
    using Draft=std::array<char,64>;
    Document* owner_=nullptr;
    std::uint64_t image_=0,epoch_=0,revision_=0;
    Draft width_{},height_{};
    bool requested_=false,active_=false;
    std::string error_;

    static Draft format(double value) {
        std::ostringstream text;
        text.imbue(std::locale::classic());
        text<<std::setprecision(std::numeric_limits<double>::max_digits10)<<value;
        Draft draft{};
        const auto formatted=text.str();
        formatted.copy(draft.data(),draft.size()-1);
        return draft;
    }

    static std::optional<double> parse(const Draft& draft) {
        const std::string_view text(draft.data());
        const auto begin=text.find_first_not_of(" \t");
        if(begin==std::string_view::npos)return {};
        auto number=text.substr(begin,text.find_last_not_of(" \t")-begin+1);
        if(number.front()=='+') {
            number.remove_prefix(1);
            if(!number.empty() && number.front()=='-')return {};
        }
        return finite_decimal_number(std::string(number));
    }

    bool field(const char* key,const char* stable,Draft& draft) {
        const auto label=ui::unit_caption(key,ui::unit::um,stable);
        const auto spoken=ui::unit_text(key,ui::i18n::text("Micrometres"));
        ui::SetNextItemWidth(-1);
        return ui::InputTextLiteral(label.c_str(),spoken.c_str(),draft.data(),draft.size());
    }
public:
    bool active() const {return active_;}
    void open(Document& document,std::uint64_t image,std::uint64_t epoch) {
        owner_=&document;image_=image;epoch_=epoch;revision_=document.calibration_revision();
        width_=format(document.pixel_width_um().value_or(0));height_=format(document.pixel_height_um().value_or(0));
        error_.clear();requested_=active_=true;
    }
    void draw(Document* document,std::uint64_t image,std::uint64_t epoch) {
        if(requested_) {ui::OpenDialog(ui::DialogKind::Calibration);requested_=false;}
        const bool valid=document && document==owner_ && image==image_ && epoch==epoch_ && document->calibration_revision()==revision_;
        ui::DialogState state(valid,false);state.dismiss_requested=!active_;
        state.accessibility_owner=image_;
        ui::RenderDialog(ui::DialogKind::Calibration,state,{}, {&error_},[&](ui::DialogControls&) {
            ui::TextWrapped("Physical pixel size applies to measurements. Image pixels remain unchanged.");
            const bool width_changed=field("Pixel width (%s)","Pixel width (um)",width_);
            const bool height_changed=field("Pixel height (%s)","Pixel height (um)",height_);
            if(width_changed || height_changed)error_.clear();
            ui::TextWrapped("Clear removes physical calibration. This edit can be undone.");
        },[&](ui::DialogAction action) {
            if(action==ui::DialogAction::Cancel) {active_=false;return ui::DialogOutcome::Success;}
            if(!valid)return ui::DialogOutcome::Refused;
            try {
                if(action==ui::DialogAction::Discard)document->clear_calibration();
                else {
                    const auto width=parse(width_),height=parse(height_);
                    if(!width || !height) {
                        error_=ui::i18n::text(!width?"Enter a valid pixel width.":"Enter a valid pixel height.");
                        return ui::DialogOutcome::Refused;
                    }
                    document->set_calibration(*width,*height);
                }
                active_=false;error_.clear();return ui::DialogOutcome::Success;
            } catch(const std::exception& e) {error_=ui::i18n::text(e.what());return ui::DialogOutcome::Refused;}
        });
    }
};
}
