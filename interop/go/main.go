// The other side of the interop tests, with quic-go: a server that sends everything back,
// and a client that tries one thing after the other and says how each went.
package main

import (
	"bytes"
	"context"
	"crypto/tls"
	"crypto/x509"
	"errors"
	"flag"
	"fmt"
	"io"
	"net"
	"os"
	"sync"
	"time"

	"github.com/quic-go/quic-go"
)

var (
	port    = flag.Int("port", 0, "UDP port")
	cert    = flag.String("cert", "", "certificate, PEM")
	key     = flag.String("key", "", "its key, PEM")
	ca      = flag.String("ca", "", "authority, PEM")
	retry   = flag.Bool("retry", false, "ask every client for a proof of its address")
	version = flag.Int("version", 1, "version of QUIC")
	ask     = flag.Bool("ask", false, "ask clients for a certificate")
)

func config() *quic.Config {
	v := quic.Version1
	if *version == 2 {
		v = quic.Version2
	}
	return &quic.Config{
		Versions:              []quic.Version{v},
		EnableDatagrams:       true,
		Allow0RTT:             true,
		MaxIdleTimeout:        10 * time.Second,
		MaxIncomingStreams:    200,
		MaxIncomingUniStreams: 200,
	}
}

func pool() *x509.CertPool {
	p := x509.NewCertPool()
	pem, err := os.ReadFile(*ca)
	check(err)
	p.AppendCertsFromPEM(pem)
	return p
}

func check(err error) {
	if err != nil {
		fmt.Println("failed:", err)
		os.Exit(1)
	}
}

// ================================================================ the server

func serve() {
	pair, err := tls.LoadX509KeyPair(*cert, *key)
	check(err)
	conf := &tls.Config{Certificates: []tls.Certificate{pair}, NextProtos: []string{"cafe"}}
	if *ask {
		conf.ClientAuth = tls.RequireAndVerifyClientCert
		conf.ClientCAs = pool()
	}
	udp, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1), Port: *port})
	check(err)
	t := &quic.Transport{Conn: udp, VerifySourceAddress: func(net.Addr) bool { return *retry }}
	l, err := t.ListenEarly(conf, config())
	check(err)
	fmt.Println("ready")
	for {
		c, err := l.Accept(context.Background())
		check(err)
		go echo(c)
	}
}

func echo(c *quic.Conn) {
	go func() {
		for {
			d, err := c.ReceiveDatagram(context.Background())
			if err != nil {
				return
			}
			_ = c.SendDatagram(d)
		}
	}()
	go func() {
		for {
			s, err := c.AcceptUniStream(context.Background())
			if err != nil {
				return
			}
			go func() {
				data, err := io.ReadAll(s)
				if err != nil {
					return
				}
				back, err := c.OpenUniStreamSync(context.Background())
				if err != nil {
					return
				}
				_, _ = back.Write(data)
				_ = back.Close()
			}()
		}
	}()
	for {
		s, err := c.AcceptStream(context.Background())
		if err != nil {
			return
		}
		go func() {
			data, err := io.ReadAll(s)
			if err != nil {
				s.CancelWrite(7)
				return
			}
			switch string(data) {
			case "please reset":
				s.CancelWrite(42)
			case "please close":
				_ = c.CloseWithError(9, "as you wish")
			default:
				_, _ = s.Write(data)
				_ = s.Close()
			}
		}()
	}
}

// ================================================================ the client

func try(name string, f func() error) {
	done := make(chan error, 1)
	go func() { done <- f() }()
	select {
	case err := <-done:
		if err != nil {
			fmt.Printf("FAILED %s: %v\n", name, err)
		} else {
			fmt.Printf("ok %s\n", name)
		}
	case <-time.After(15 * time.Second):
		fmt.Printf("FAILED %s: nothing for 15 seconds\n", name)
	}
}

func ping(c *quic.Conn, data []byte) error {
	s, err := c.OpenStreamSync(context.Background())
	if err != nil {
		return err
	}
	go func() {
		_, _ = s.Write(data)
		_ = s.Close()
	}()
	back, err := io.ReadAll(s)
	if err != nil {
		return err
	}
	if !bytes.Equal(back, data) {
		return fmt.Errorf("%d of %d bytes came back", len(back), len(data))
	}
	return nil
}

func client() {
	conf := &tls.Config{
		RootCAs:            pool(),
		ServerName:         "shop.example",
		NextProtos:         []string{"cafe"},
		ClientSessionCache: tls.NewLRUClientSessionCache(10),
	}
	if *cert != "" {
		pair, err := tls.LoadX509KeyPair(*cert, *key)
		check(err)
		conf.Certificates = []tls.Certificate{pair}
	}
	to := &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1), Port: *port}
	udp, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	check(err)
	t := &quic.Transport{Conn: udp}
	store := quic.NewLRUTokenStore(4, 4)
	qc := config()
	qc.TokenStore = store
	ctx := context.Background()

	var c *quic.Conn
	try("handshake", func() error {
		c, err = t.Dial(ctx, to, conf, qc)
		return err
	})
	if c == nil {
		return
	}
	big := bytes.Repeat([]byte("0123456789abcdef"), 5<<20/16)
	try("small", func() error { return ping(c, []byte("hello")) })
	try("empty", func() error { return ping(c, nil) })
	try("5 MB", func() error { return ping(c, big) })
	try("300 streams", func() error {
		var wg sync.WaitGroup
		errs := make(chan error, 300)
		for i := 0; i < 300; i++ {
			wg.Add(1)
			go func() {
				defer wg.Done()
				if err := ping(c, []byte(fmt.Sprintf("stream %d", i))); err != nil {
					errs <- err
				}
			}()
		}
		wg.Wait()
		close(errs)
		return <-errs
	})
	try("one way", func() error {
		s, err := c.OpenUniStreamSync(ctx)
		if err != nil {
			return err
		}
		_, _ = s.Write([]byte("up"))
		_ = s.Close()
		r, err := c.AcceptUniStream(ctx)
		if err != nil {
			return err
		}
		data, err := io.ReadAll(r)
		if err == nil && string(data) != "up" {
			err = errors.New(string(data))
		}
		return err
	})
	try("messages", func() error {
		if err := c.SendDatagram([]byte("message")); err != nil {
			return err
		}
		d, err := c.ReceiveDatagram(ctx)
		if err == nil && string(d) != "message" {
			err = errors.New(string(d))
		}
		return err
	})
	try("reset", func() error {
		s, err := c.OpenStreamSync(ctx)
		if err != nil {
			return err
		}
		_, _ = s.Write([]byte("please reset"))
		_ = s.Close()
		_, err = io.ReadAll(s)
		var e *quic.StreamError
		if !errors.As(err, &e) || e.ErrorCode != 42 {
			return fmt.Errorf("got %v", err)
		}
		return nil
	})
	try("another way", func() error {
		other, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
		if err != nil {
			return err
		}
		path, err := c.AddPath(&quic.Transport{Conn: other})
		if err != nil {
			return err
		}
		if err := path.Probe(ctx); err != nil {
			return err
		}
		if err := path.Switch(); err != nil {
			return err
		}
		return ping(c, big[:200000])
	})
	try("closed by the server", func() error {
		s, err := c.OpenStreamSync(ctx)
		if err != nil {
			return err
		}
		_, _ = s.Write([]byte("please close"))
		_ = s.Close()
		<-c.Context().Done()
		var e *quic.ApplicationError
		if !errors.As(context.Cause(c.Context()), &e) || e.ErrorCode != 9 || e.ErrorMessage != "as you wish" {
			return fmt.Errorf("got %v", context.Cause(c.Context()))
		}
		return nil
	})
	try("coming back with early data", func() error {
		c, err := t.DialEarly(ctx, to, conf, qc)
		if err != nil {
			return err
		}
		if err := ping(c, []byte("early")); err != nil {
			return err
		}
		<-c.HandshakeComplete()
		state := c.ConnectionState()
		if !state.TLS.DidResume || !state.Used0RTT {
			return fmt.Errorf("resumed %v, early %v", state.TLS.DidResume, state.Used0RTT)
		}
		return c.CloseWithError(0, "")
	})
}

func main() {
	flag.Parse()
	switch flag.Arg(0) {
	case "serve-web":
		serveWeb()
		return
	case "web":
		webClient()
		return
	}
	if *ca != "" && flag.Arg(0) != "serve" {
		client()
	} else {
		serve()
	}
}
