import com.luka.carplay.core.CarplayStartupTrace;
import com.luka.carplay.framework.Log;

public final class CarplayStartupTraceTest {
    private static void check(boolean condition) {
        if (!condition) throw new AssertionError();
    }
    public static void main(String[] args) {
        CarplayStartupTrace.event(null, "safe_proxy_dsi_target", -1);
        check(Log.last.indexOf("stage=safe_proxy_dsi_target owner=null state=-1") >= 0);
        CarplayStartupTrace.event(new Object(), "update_dsi_state:return", 1);
        check(Log.last.indexOf("owner=java.lang.Object state=1") >= 0);
        String returned = Log.last;
        CarplayStartupTrace.event(new Object(), "update_dsi_state:enter", 2);
        CarplayStartupTrace.event(new Object(), "lifecycle_start_service:proxy_call", -1);
        check(returned.equals(Log.last));
        CarplayStartupTrace.failure(new Object(), "start_service_command:throw", new IllegalArgumentException());
        check(Log.last.indexOf("exception=java.lang.IllegalArgumentException") >= 0);
        String last = Log.last;
        CarplayStartupTrace.event(new Object(), "controller_adding_service:enter", 0);
        check(last.equals(Log.last));
        Log.fail = true;
        CarplayStartupTrace.event(null, "synthetic", 0);
        CarplayStartupTrace.failure(null, "synthetic", new Error());
        check(last.equals(Log.last));
        System.out.println("CarPlay startup trace: state/target/exception records and logger-failure isolation PASS");
    }
}
