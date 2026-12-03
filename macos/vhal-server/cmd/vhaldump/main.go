// Dumps every (property, areaId) pair a VHAL server reports.
//
// Used to resolve the symbolic Constants::/enum names in the property config
// without reimplementing AOSP's constant tables: the running prebuilt already
// resolved them, so its GetAllPropertyConfig output *is* the answer.
package main

import (
	"context"
	"flag"
	"fmt"
	"io"
	"os"
	"sort"
	"time"

	"google.golang.org/grpc"
	"google.golang.org/grpc/credentials/insecure"
	"google.golang.org/protobuf/types/known/emptypb"

	pb "github.com/cuttlefish-macos/vhal-server/gen/vehicle"
)

func main() {
	addr := flag.String("addr", "127.0.0.1:9300", "")
	flag.Parse()
	cc, err := grpc.NewClient(*addr, grpc.WithTransportCredentials(insecure.NewCredentials()))
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
	defer cc.Close()
	ctx, cancel := context.WithTimeout(context.Background(), 30*time.Second)
	defer cancel()
	st, err := pb.NewVehicleServerClient(cc).GetAllPropertyConfig(ctx, &emptypb.Empty{})
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
	type row struct {
		prop  int32
		areas []int32
	}
	var rows []row
	for {
		c, err := st.Recv()
		if err == io.EOF {
			break
		}
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			os.Exit(1)
		}
		r := row{prop: c.GetProp()}
		for _, ac := range c.GetAreaConfigs() {
			r.areas = append(r.areas, ac.GetAreaId())
		}
		rows = append(rows, r)
	}
	sort.Slice(rows, func(i, j int) bool { return rows[i].prop < rows[j].prop })
	for _, r := range rows {
		fmt.Printf("%d", r.prop)
		for _, a := range r.areas {
			fmt.Printf(" %d", a)
		}
		fmt.Println()
	}
}
