#pragma once

namespace pipedal {

class PiPedalConfiguration;
class WebServer;

void ConfigureExtraFeatures(WebServer& server, const PiPedalConfiguration& config);

} // namespace pipedal
