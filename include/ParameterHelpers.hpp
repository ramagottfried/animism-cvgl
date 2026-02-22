#pragma once

#include "IControllable.hpp"
#include "cvglConversions.hpp"
#include <glm/glm.hpp>

/**
 * @file ParameterHelpers.hpp
 * @brief Contains template helper functions to simplify the creation of ShaderParameterDefs.
 */

/**
 * @brief Creates a setter factory for a float member of an Attributes struct.
 * @tparam AttrType The concrete Attributes struct type (e.g., ScreenShaderSpec::Attributes).
 * @param member_ptr A pointer to the float member variable within the AttrType struct.
 * @return A fully-formed setter_factory function.
 */
template<typename AttrType>
std::function<std::function<void(const OSCAtomVector&)>(void*)>
make_float_setter_factory(float AttrType::*member_ptr) {
    return [member_ptr](void* attrs_untyped) -> std::function<void(const OSCAtomVector&)> {
        return [attrs_untyped, member_ptr](const OSCAtomVector& v) {
            if (auto* attrs = static_cast<AttrType*>(attrs_untyped)) {
                (attrs->*member_ptr) = v.getFloat();
            }
        };
    };
}

/**
 * @brief Creates a setter factory for a glm::vec4 color member of an Attributes struct.
 */
template<typename AttrType>
std::function<std::function<void(const OSCAtomVector&)>(void*)>
make_color_setter_factory(glm::vec4 AttrType::*member_ptr) {
    return [member_ptr](void* attrs_untyped) -> std::function<void(const OSCAtomVector&)> {
        return [attrs_untyped, member_ptr](const OSCAtomVector& v) {
            if (auto* attrs = static_cast<AttrType*>(attrs_untyped)) {
                auto rgba = cvgl::getRGBA(const_cast<OSCAtomVector&>(v));
                if (rgba.size() == 4) {
                    (attrs->*member_ptr) = glm::vec4(rgba[0], rgba[1], rgba[2], rgba[3]);
                }
            }
        };
    };
}

/**
 * @brief Creates a setter factory for a glm::vec2 member of an Attributes struct.
 */
template<typename AttrType>
std::function<std::function<void(const OSCAtomVector&)>(void*)>
make_vec2_setter_factory(glm::vec2 AttrType::*member_ptr) {
    return [member_ptr](void* attrs_untyped) -> std::function<void(const OSCAtomVector&)> {
        return [attrs_untyped, member_ptr](const OSCAtomVector& v) {
            if (auto* attrs = static_cast<AttrType*>(attrs_untyped)) {
                if (v.size() == 2) {
                    (attrs->*member_ptr) = glm::vec2(v.template get<float>(0), v.template get<float>(1));
                }
            }
        };
    };
}

/**
 * @brief Creates a setter factory for a glm::vec4 member of an Attributes struct.
 */
template<typename AttrType>
std::function<std::function<void(const OSCAtomVector&)>(void*)>
make_vec4_setter_factory(glm::vec4 AttrType::*member_ptr) {
    return [member_ptr](void* attrs_untyped) -> std::function<void(const OSCAtomVector&)> {
        return [attrs_untyped, member_ptr](const OSCAtomVector& v) {
            if (auto* attrs = static_cast<AttrType*>(attrs_untyped)) {
                if (v.size() == 3) { // for x, y, r
                    (attrs->*member_ptr) = glm::vec4(v.template get<float>(0), v.template get<float>(1), v.template get<float>(2), 0.f);
                } else if (v.size() == 4) {
                    (attrs->*member_ptr) = glm::vec4(v.template get<float>(0), v.template get<float>(1), v.template get<float>(2), v.template get<float>(3));
                }
            }
        };
    };
}