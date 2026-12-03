package main

// Compares two VHAL servers over gRPC: config counts, and GetValues for a sample.
import (
	"context"
	"flag"
	"fmt"
	"io"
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
		fmt.Println("dial:", err)
		return
	}
	defer cc.Close()
	c := pb.NewVehicleServerClient(cc)
	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()

	st, err := c.GetAllPropertyConfig(ctx, &emptypb.Empty{})
	if err != nil {
		fmt.Println("GetAllPropertyConfig:", err)
		return
	}
	var props []int32
	areas := 0
	for {
		cfg, err := st.Recv()
		if err == io.EOF {
			break
		}
		if err != nil {
			fmt.Println("recv:", err)
			return
		}
		props = append(props, cfg.GetProp())
		areas += len(cfg.GetAreaConfigs())
	}
	sort.Slice(props, func(i, j int) bool { return props[i] < props[j] })
	fmt.Printf("configs=%d areaConfigs=%d\n", len(props), areas)
	if len(props) > 0 {
		fmt.Printf("first=0x%08x last=0x%08x\n", props[0], props[len(props)-1])
	}

	// CheckHealth
	if h, err := c.CheckHealth(ctx, &emptypb.Empty{}); err == nil {
		fmt.Println("CheckHealth:", h.GetStatusCode())
	} else {
		fmt.Println("CheckHealth err:", err)
	}

	// GetValues on a few well-known properties
	for _, p := range []int32{0x11100100, 0x11400400, 0x11600207} {
		r, err := c.GetValues(ctx, &pb.VehiclePropValueRequests{
			Requests: []*pb.VehiclePropValueRequest{{
				RequestId: 1, Value: &pb.VehiclePropValue{Prop: p},
			}},
		})
		if err != nil {
			fmt.Printf("GetValues 0x%08x err: %v\n", p, err)
			continue
		}
		for _, res := range r.GetResults() {
			fmt.Printf("GetValues 0x%08x -> %v i32=%v f32=%v s=%q\n", p, res.GetStatus(),
				res.GetValue().GetInt32Values(), res.GetValue().GetFloatValues(),
				res.GetValue().GetStringValue())
		}
	}
}
