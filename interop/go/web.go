// The same for HTTP/3, with quic-go's http3.
package main

import (
	"bytes"
	"context"
	"crypto/tls"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/http/httptrace"
	"net/textproto"
	"strings"
	"sync"

	"github.com/quic-go/quic-go"
	"github.com/quic-go/quic-go/http3"
)

var bigBody = bytes.Repeat([]byte("0123456789abcdef"), 5<<20/16)

func serveWeb() {
	pair, err := tls.LoadX509KeyPair(*cert, *key)
	check(err)
	mux := http.NewServeMux()
	mux.HandleFunc("/hello", func(w http.ResponseWriter, r *http.Request) { fmt.Fprintf(w, "hello %s", r.Header.Get("X-Name")) })
	mux.HandleFunc("/echo", func(w http.ResponseWriter, r *http.Request) { _, _ = io.Copy(w, r.Body) })
	mux.HandleFunc("/big", func(w http.ResponseWriter, r *http.Request) { _, _ = w.Write(bigBody) })
	mux.HandleFunc("/after", func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Trailer", "X-Sum")
		data, _ := io.ReadAll(r.Body)
		_, _ = w.Write([]byte("body"))
		w.Header().Set("X-Sum", fmt.Sprintf("%d %s", len(data), r.Trailer.Get("X-Sum")))
	})
	mux.HandleFunc("/informed", func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Link", "</style.css>; rel=preload")
		w.WriteHeader(103)
		_, _ = w.Write([]byte("page"))
	})
	mux.HandleFunc("/talk", func(w http.ResponseWriter, r *http.Request) {
		if r.Method != "CONNECT" || r.Proto != "echo" {
			w.WriteHeader(400)
			return
		}
		w.WriteHeader(200)
		w.(http.Flusher).Flush()
		s := w.(http3.HTTPStreamer).HTTPStream()
		go func() {
			for {
				d, err := s.ReceiveDatagram(context.Background())
				if err != nil {
					return
				}
				_ = s.SendDatagram(d)
			}
		}()
		_, _ = io.Copy(s, s)
		_ = s.Close()
	})
	conf := &tls.Config{Certificates: []tls.Certificate{pair}, NextProtos: []string{"h3"}}
	udp, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1), Port: *port})
	check(err)
	s := &http3.Server{Handler: mux, TLSConfig: conf, QUICConfig: config(), EnableDatagrams: true}
	fmt.Println("ready")
	check(s.Serve(udp))
}

func webClient() {
	udp, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	check(err)
	qt := &quic.Transport{Conn: udp}
	conf := &tls.Config{RootCAs: pool(), ServerName: "shop.example", ClientSessionCache: tls.NewLRUClientSessionCache(10)}
	tr := &http3.Transport{TLSClientConfig: conf, QUICConfig: config(), EnableDatagrams: true,
		Dial: func(ctx context.Context, addr string, t *tls.Config, q *quic.Config) (*quic.Conn, error) {
			to, err := net.ResolveUDPAddr("udp", addr)
			if err != nil {
				return nil, err
			}
			return qt.DialEarly(ctx, to, t, q)
		}}
	at := fmt.Sprintf("https://127.0.0.1:%d", *port)
	ask := func(method, path string, body []byte, want string) error {
		var in io.Reader
		if body != nil {
			in = bytes.NewReader(body)
		}
		req, err := http.NewRequest(method, at+path, in)
		if err != nil {
			return err
		}
		req.Header.Set("X-Name", "Zoé")
		r, err := tr.RoundTrip(req)
		if err != nil {
			return err
		}
		data, err := io.ReadAll(r.Body)
		if err != nil {
			return err
		}
		if got := fmt.Sprintf("%d %s", r.StatusCode, data); got != want {
			return fmt.Errorf("got %.60q (%d bytes)", got, len(got))
		}
		return nil
	}
	try("a question", func() error { return ask("GET", "/hello", nil, "200 hello Zoé") })
	try("only the head", func() error { return ask("HEAD", "/hello", nil, "200 ") })
	try("a body back", func() error { return ask("POST", "/echo", []byte("bonjour"), "200 bonjour") })
	try("5 MB back", func() error { return ask("POST", "/echo", bigBody, "200 "+string(bigBody)) })
	try("5 MB", func() error { return ask("GET", "/big", nil, "200 "+string(bigBody)) })
	try("not found", func() error {
		r, err := tr.RoundTrip(must(http.NewRequest("GET", at+"/nothing", nil)))
		if err != nil {
			return err
		}
		defer r.Body.Close()
		if r.StatusCode != 404 {
			return fmt.Errorf("got %d", r.StatusCode)
		}
		return nil
	})
	try("300 questions", func() error {
		var wg sync.WaitGroup
		errs := make(chan error, 300)
		for i := 0; i < 300; i++ {
			wg.Add(1)
			go func() {
				defer wg.Done()
				if err := ask("GET", "/hello", nil, "200 hello Zoé"); err != nil {
					errs <- err
				}
			}()
		}
		wg.Wait()
		close(errs)
		return <-errs
	})
	try("headers after the body", func() error {
		req := must(http.NewRequest("POST", at+"/after", io.NopCloser(strings.NewReader("abc"))))
		req.Trailer = http.Header{"X-Sum": {"42"}}
		r, err := tr.RoundTrip(req)
		if err != nil {
			return err
		}
		if _, err := io.ReadAll(r.Body); err != nil {
			return err
		}
		if got := r.Trailer.Get("X-Sum"); got != "3 42" {
			return fmt.Errorf("got %q", got)
		}
		return nil
	})
	try("news before the answer", func() error {
		links := ""
		trace := &httptrace.ClientTrace{Got1xxResponse: func(code int, h textproto.MIMEHeader) error {
			links = fmt.Sprintf("%d %s", code, h.Get("Link"))
			return nil
		}}
		req := must(http.NewRequestWithContext(httptrace.WithClientTrace(context.Background(), trace), "GET", at+"/informed", nil))
		r, err := tr.RoundTrip(req)
		if err != nil {
			return err
		}
		defer r.Body.Close()
		if r.StatusCode != 200 || links != "103 </style.css>; rel=preload" {
			return fmt.Errorf("got %d after %q", r.StatusCode, links)
		}
		return nil
	})
	try("headers that are too large", func() error {
		req := must(http.NewRequest("GET", at+"/hello", nil))
		req.Header.Set("X-Long", strings.Repeat("z", 200_000))
		r, err := tr.RoundTrip(req)
		if err != nil {
			// It knew that the server doesn't take them.
			return nil
		}
		defer r.Body.Close()
		if r.StatusCode != 431 {
			return fmt.Errorf("got %d", r.StatusCode)
		}
		return nil
	})
	try("another protocol", func() error {
		udp, err := net.ListenUDP("udp", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
		if err != nil {
			return err
		}
		one := conf.Clone()
		one.NextProtos = []string{"h3"}
		c, err := quic.Dial(context.Background(), udp, &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1), Port: *port}, one, config())
		if err != nil {
			return err
		}
		h := (&http3.Transport{EnableDatagrams: true}).NewClientConn(c)
		<-h.ReceivedSettings()
		if s := h.Settings(); !s.EnableExtendedConnect || !s.EnableDatagrams {
			return errors.New("the server doesn't say that it speaks others")
		}
		s, err := h.OpenRequestStream(context.Background())
		if err != nil {
			return err
		}
		req := must(http.NewRequest("CONNECT", "https://shop.example/talk", nil))
		req.Proto = "echo"
		if err := s.SendRequestHeader(req); err != nil {
			return err
		}
		r, err := s.ReadResponse()
		if err != nil || r.StatusCode != 200 {
			return fmt.Errorf("%v %v", r, err)
		}
		if err := s.SendDatagram([]byte("datagram")); err != nil {
			return err
		}
		if d, err := s.ReceiveDatagram(context.Background()); err != nil || string(d) != "datagram" {
			return fmt.Errorf("%q %v", d, err)
		}
		_, _ = s.Write([]byte("bytes"))
		_ = s.Close()
		if data, err := io.ReadAll(s); err != nil || string(data) != "bytes" {
			return fmt.Errorf("%q %v", data, err)
		}
		return c.CloseWithError(0x100, "")
	})
	try("coming back with an early question", func() error {
		tr.CloseIdleConnections()
		req := must(http.NewRequest(http3.MethodGet0RTT, at+"/hello", nil))
		r, err := tr.RoundTrip(req)
		if err != nil {
			return err
		}
		if _, err := io.ReadAll(r.Body); err != nil {
			return err
		}
		if !r.TLS.DidResume {
			return errors.New("they didn't remember each other")
		}
		return nil
	})
	_ = tr.Close()
}

func must(r *http.Request, err error) *http.Request {
	check(err)
	return r
}
