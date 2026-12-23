CXX      = g++
CXXFLAGS = -std=c++17 -pthread -Wall -I include -I .

all: server client lb
server: src/server.cpp src/scheduler.cpp src/worker.cpp
	$(CXX) $(CXXFLAGS) -o server \
		src/server.cpp \
		src/scheduler.cpp \
		src/worker.cpp

client: src/client.cpp
	$(CXX) $(CXXFLAGS) -o client src/client.cpp

lb: src/lb.cpp
	$(CXX) $(CXXFLAGS) -o lb src/lb.cpp

clean:
	rm -f server client