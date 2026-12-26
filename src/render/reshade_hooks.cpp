#include "reshade.hpp"
#include "renderer.hpp"

#include <Geode/Geode.hpp>
#include <Geode/modify/CCNode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>

using namespace geode::prelude;


class $modify(SkkReshadeGameLayer, GJBaseGameLayer) {
    static void onModify(auto& self) {
        if (!self.setHookPriorityPre("GJBaseGameLayer::visit", Priority::VeryLate)) {
            log::warn("ReShade: unable to set GJBaseGameLayer::visit hook priority");
        }
        if (auto res = self.getHook("GJBaseGameLayer::visit")) {
            skkbot2::render::reshade::registerLiveLayerHook(res.unwrap());
        } else {
            log::warn("ReShade: unable to register GJBaseGameLayer::visit hook");
        }
    }

    void visit() {
        if (!skkbot2::render::Renderer::get().isRecording() &&
            !skkbot2::render::reshade::shouldWrapScene() &&
            skkbot2::render::reshade::shouldWrapLive() &&
            static_cast<GJBaseGameLayer*>(this) == GJBaseGameLayer::get()) {
            skkbot2::render::reshade::renderLive([this] {
                GJBaseGameLayer::visit();
            });
            return;
        }
        GJBaseGameLayer::visit();
    }
};

class $modify(SkkReshadeSceneNode, CCNode) {
    static void onModify(auto& self) {
        if (!self.setHookPriorityPre("cocos2d::CCNode::visit", Priority::VeryLate)) {
            log::warn("ReShade: unable to set CCNode::visit hook priority");
        }
        if (auto res = self.getHook("cocos2d::CCNode::visit")) {
            skkbot2::render::reshade::registerLiveSceneHook(res.unwrap());
        } else {
            log::warn("ReShade: unable to register CCNode::visit hook");
        }
    }

    void visit() {
        if (skkbot2::render::reshade::excludeCaptureIntercept(this)) return;
        if (skkbot2::render::reshade::shouldWrapScene()) {
            auto* director = CCDirector::get();
            if (director &&
                !skkbot2::render::Renderer::get().isRecording() &&
                static_cast<CCNode*>(this) == director->getRunningScene()) {
                skkbot2::render::reshade::renderLive([this] {
                    CCNode::visit();
                });
                return;
            }
        }
        CCNode::visit();
    }
};
