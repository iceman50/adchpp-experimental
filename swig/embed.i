// Subset of the api intended for embedded use

%include "adchpp.i"

%extend adchpp::ClientManager {
	time_t getStartTime() const {
		return self->getCore().getStartTime();
	}

	uint32_t getUpTime() const {
		return self->getCore().getUpTime();
	}
}
