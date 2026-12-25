# Zero Flash cost when the Agent switch is off (same pattern as minihub_mcp_server).
if(NOT CONFIG_MINIHUB_AGENT)
    idf_component_register()
    return()
endif()

set(_AGENT_REQUIRES
    minihub_core minihub_config minihub_auth minihub_mcp_server minihub_net minihub_web
    json esp_http_server espressif__cjson joltwallet__littlefs
    minihub_claw
)

idf_component_register(
    SRCS "minihub_agent.c" "minihub_agent_config.c" "minihub_agent_tools.c" "minihub_agent_http.c"
    INCLUDE_DIRS "include"
    REQUIRES ${_AGENT_REQUIRES}
    # IDF EMBED_TXTFILES derives symbols from the basename only, so embedded
    # sources must have unique names; release_embedded_skill() writes them as
    # <id>/SKILL.md on /data/agent/skills.
    EMBED_TXTFILES
        "skills/minihub_control.SKILL.md"
        "skills/minihub_automation.SKILL.md"
)

# IDF 6.2 component manager keeps only this yml's deps; re-link local components.
target_link_libraries(${COMPONENT_LIB} PUBLIC
    idf::minihub_core
    idf::minihub_config
    idf::minihub_auth
    idf::minihub_mcp_server
    idf::minihub_net
    idf::minihub_web
    idf::json
    idf::minihub_claw
)
