all:client tcpepoll rtmp_server

client:myclient.cpp
	g++ -g -o myclient myclient.cpp
tcpepoll:mytcpepoll.cpp InetAddress.cpp Socket.cpp Epoll.cpp Channel.cpp Eventloop.cpp Tcpserver.cpp Acceptor.cpp Connect.cpp Buffer.cpp EchoServer.cpp ThreadPool.cpp
	g++ -g -o mytcpepoll mytcpepoll.cpp InetAddress.cpp Socket.cpp Epoll.cpp Channel.cpp Eventloop.cpp Tcpserver.cpp Acceptor.cpp Connect.cpp Buffer.cpp EchoServer.cpp ThreadPool.cpp -lpthread

rtmp_server:rtmp_main.cpp InetAddress.cpp Socket.cpp Epoll.cpp Channel.cpp Eventloop.cpp Acceptor.cpp Buffer.cpp ThreadPool.cpp RtmpConnection.cpp RtmpChunk.cpp AmfCodec.cpp MediaSource.cpp RtmpServer.cpp
	g++ -g -std=c++11 -o rtmp_server rtmp_main.cpp InetAddress.cpp Socket.cpp Epoll.cpp Channel.cpp Eventloop.cpp Acceptor.cpp Buffer.cpp ThreadPool.cpp RtmpConnection.cpp RtmpChunk.cpp AmfCodec.cpp MediaSource.cpp RtmpServer.cpp -lpthread

clean:
	rm -f client tcpepoll rtmp_server
