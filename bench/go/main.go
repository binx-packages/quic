// The works of bench/speed.bx with quic-go and its http3, both sides.
package main

import (
	"context"
	"crypto/tls"
	"crypto/x509"
	"fmt"
	"io"
	"net"
	"net/http"
	"os"
	"strconv"
	"sync"
	"time"

	"github.com/quic-go/quic-go"
	"github.com/quic-go/quic-go/http3"
)

const (
	block       = 262_144
	many        = 64
	connections = 500
	requests    = 20_000
)

func check(err error) {
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}

func main() {
	port, err := strconv.Atoi(os.Args[2])
	check(err)
	dir := os.Args[3]
	switch os.Args[1] {
	case "serve":
		serve(port, dir)
	case "hold":
		hold(port, dir)
	default:
		took := work(os.Args[1], port, dir)
		fmt.Println(float64(took.Nanoseconds()) / 1e6)
	}
}

// ================================================================ the server

func serve(port int, dir string) {
	pair, err := tls.LoadX509KeyPair(dir+"/server.pem", dir+"/server.key")
	check(err)
	l, err := quic.ListenAddr(at(port), &tls.Config{Certificates: []tls.Certificate{pair}, NextProtos: []string{"speed"}}, nil)
	check(err)
	mux := http.NewServeMux()
	mux.HandleFunc("/", func(w http.ResponseWriter, _ *http.Request) {
		w.Header().Set("Content-Type", "text/plain; charset=utf-8")
		_, _ = io.WriteString(w, "hello")
	})
	web := &http3.Server{Addr: at(port + 1), Handler: mux, TLSConfig: http3.ConfigureTLSConfig(&tls.Config{Certificates: []tls.Certificate{pair}})}
	go func() { check(web.ListenAndServe()) }()
	fmt.Println("ready")
	for {
		c, err := l.Accept(context.Background())
		check(err)
		go func() {
			for {
				s, err := c.AcceptStream(context.Background())
				if err != nil {
					return
				}
				go func() {
					n, err := io.Copy(io.Discard, s)
					if n == 1 {
						data := make([]byte, block)
						for range 256 {
							if _, err := s.Write(data); err != nil {
								return
							}
						}
						_ = s.Close()
						return
					}
					if err == nil {
						_, _ = fmt.Fprint(s, n)
						_ = s.Close()
					}
				}()
			}
		}()
	}
}

func at(port int) string { return fmt.Sprintf("127.0.0.1:%d", port) }

// ================================================================ the client

func trust(dir string) *tls.Config {
	pem, err := os.ReadFile(dir + "/ca.pem")
	check(err)
	pool := x509.NewCertPool()
	pool.AppendCertsFromPEM(pem)
	return &tls.Config{RootCAs: pool, ServerName: "shop.example", NextProtos: []string{"speed"}}
}

func transport() *quic.Transport {
	udp, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	check(err)
	return &quic.Transport{Conn: udp}
}

func work(what string, port int, dir string) time.Duration {
	conf := trust(dir)
	to, err := net.ResolveUDPAddr("udp", at(port))
	check(err)
	var all sync.WaitGroup
	switch what {
	case "connect":
		from := time.Now()
		for i := range 8 {
			times := connections / 8
			if i < connections%8 {
				times++
			}
			all.Go(func() {
				t := transport()
				for range times {
					c, err := t.Dial(context.Background(), to, conf, nil)
					check(err)
					_ = c.CloseWithError(0, "")
				}
			})
		}
		all.Wait()
		return time.Since(from)
	case "requests":
		conf.NextProtos = nil
		client := http.Client{Transport: &http3.Transport{TLSClientConfig: conf}}
		url := "https://" + at(port+1) + "/"
		get(client, url)
		from := time.Now()
		for i := range many {
			times := requests / many
			if i < requests%many {
				times++
			}
			all.Go(func() {
				for range times {
					get(client, url)
				}
			})
		}
		all.Wait()
		return time.Since(from)
	}
	c, err := transport().Dial(context.Background(), to, conf, nil)
	check(err)
	if what == "down" {
		from := time.Now()
		s, err := c.OpenStreamSync(context.Background())
		check(err)
		_, err = s.Write([]byte("1"))
		check(err)
		check(s.Close())
		n, err := io.Copy(io.Discard, s)
		check(err)
		if n != 256*block {
			check(fmt.Errorf("only %d bytes came", n))
		}
		return time.Since(from)
	}
	streams := many
	if what == "one" {
		streams = 1
	}
	data := make([]byte, block)
	from := time.Now()
	for range streams {
		all.Go(func() {
			s, err := c.OpenStreamSync(context.Background())
			check(err)
			for range 256 / streams {
				_, err = s.Write(data)
				check(err)
			}
			check(s.Close())
			told, err := io.ReadAll(s)
			check(err)
			if string(told) != strconv.Itoa(256/streams*block) {
				check(fmt.Errorf("the server counted %s", told))
			}
		})
	}
	all.Wait()
	return time.Since(from)
}

func get(client http.Client, url string) {
	r, err := client.Get(url)
	check(err)
	body, err := io.ReadAll(r.Body)
	check(err)
	_ = r.Body.Close()
	if string(body) != "hello" {
		check(fmt.Errorf("another answer"))
	}
}

func hold(port int, dir string) {
	conf := trust(dir)
	to, err := net.ResolveUDPAddr("udp", at(port))
	check(err)
	t := transport()
	var all []*quic.Conn
	for range connections {
		c, err := t.Dial(context.Background(), to, conf, nil)
		check(err)
		all = append(all, c)
	}
	fmt.Println("held")
	time.Sleep(8 * time.Second)
	fmt.Println(len(all))
}
