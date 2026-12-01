CXX = g++
TARGET ?= bookgenerator.exe

NSHOGI_DIR := ../src/nshogi/src
NSHOGI_SRCS := $(wildcard $(NSHOGI_DIR)/core/*.cc) \
	$(wildcard $(NSHOGI_DIR)/core/internal/*.cc) \
	$(NSHOGI_DIR)/io/csa.cc

CPPFLAGS += -I$(NSHOGI_DIR)
CXXFLAGS ?= -O3 -march=native
CXXFLAGS += -std=c++20
LDFLAGS ?=

.PHONY: all clean

all: $(TARGET)

$(TARGET): bookgenerator.cpp $(NSHOGI_SRCS)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ $(LDFLAGS) -o $@

clean:
	$(RM) $(TARGET) bookgenerator