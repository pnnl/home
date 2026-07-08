CXX = g++
CXXFLAGS = -std=c++17 -O3 -Wall -Wextra
LDFLAGS = 

SOURCES = main.cpp dram_simulator.cpp
OBJECTS = $(SOURCES:.cpp=.o)
TARGET = dram_simulator

all: $(TARGET)

$(TARGET): $(OBJECTS)
	$(CXX) $(OBJECTS) -o $@ $(LDFLAGS)

%.o: %.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

clean:
	rm -f $(OBJECTS) $(TARGET)

debug: CXXFLAGS = -std=c++17 -O0 -g -Wall -Wextra
debug: $(TARGET)

.PHONY: all clean debug